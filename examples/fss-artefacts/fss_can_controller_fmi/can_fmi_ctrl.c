/*
 * can_fmi_ctrl.c — FSS artefact: the faithful CAN controller wrapping the
 * can_controller FMU (FMI-3.0 / FMI-LS-BUS store-and-forward).
 *
 * The FMI counterpart of fss_can_controller_{systemc,rust,python}.  It receives a
 * round-trip TLM register-WRITE on "tx" (live or flat tlm::transaction — a CPU
 * writing the transmit register), feeds it to the FMU as a CanTransmit request,
 * lets simulation TIME PASS across a DoStep, then harvests the frame the FMU
 * emits and forwards it one-way as a can::frame on "can_tx".  The frame genuinely
 * resides in the controller across a step — the FMU IS the controller's notion of
 * time, not an invented variable.
 *
 * Carrier handling: a non-C++ artefact can't take the C++ producer's native fast
 * path, so it reads the TLM fields at the meta-described offsets — identical for
 * the live carrier (FSS_TLM_ID, in-proc) and the flat one (off a wire), since the
 * flat form only drops core::TypeId.  It accepts BOTH ids.  Offsets are resolved
 * by qname (fss_meta_resolve) from a runtime-flattened FSS_TLM_META; the can::frame
 * it emits uses the generated FSS_CAN_ID/META.
 *
 * Endpoints: "tx" (inbound, round-trip) + "can_tx" (outbound, one-way).
 * The FMU path is baked at compile time via FSS_FMU_PATH (set by CMake).
 */
#include "fmi.h"
#include "fmi3LsBusUtil.h"
#include "fmi3LsBusUtilCan.h"

#include "fss/artefact_abi.h"
#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/transport_abi.h"
#include "fss/known_carriers/tlm_id.h"   /* FSS_TLM_ID / FSS_TLM_META (live form) */
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID / FSS_CAN_META             */
#include "fss/c/meta.h"                  /* fss_meta_flatten / fss_meta_resolve   */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FSS_FMU_PATH
#  error "FSS_FMU_PATH must be set by CMake (target_compile_definitions)"
#endif

/* VR constants — can_controller FMU (see its modelDescription.xml). */
#define VR_RX_DATA   1u
#define VR_RX_CLOCK  2u
#define VR_TX_DATA   3u
#define VR_TX_CLOCK  4u

#define FMU_STEP_SIZE 0.001
#define OP_BUF_SIZE   256
#define FLAT_META_CAP 2048

typedef struct {
    fss_fmi_t        *fmi;
    fss_endpoint_t    tx;         /* inbound: TLM register-write (receive=derive) */
    fss_endpoint_t    can_tx;     /* outbound: can::frame (send installed at bind) */
    double            sim_time;

    /* Flattened TLM carrier: id + resolved field offsets (live==flat offsets). */
    uint8_t           flat_meta[FLAT_META_CAP];
    uint64_t          flat_meta_len, flat_id;
    uint32_t          off_locator, off_length, off_data, off_status;
    int               have_status, ready;
    fss_meta_cache_t *cache;
} can_fmi_ctrl_node_t;

/* Inbound on "tx": feed the FMU a CanTransmit request, step (time passes),
 * harvest the emitted frame, forward it as a can::frame. */
static int tx_receive(void *self, fss_carrier_t *c)
{
    can_fmi_ctrl_node_t *n = (can_fmi_ctrl_node_t *)self;
    if (!n->ready || !c || !c->data_ptr) return FSS_SEND_NO_RECEIVER;
    /* Accept both the live and flat tlm::transaction ids (same offsets). */
    if (c->id != FSS_TLM_ID && c->id != n->flat_id) return FSS_SEND_NO_RECEIVER;

    const uint8_t *region = (const uint8_t *)c->data_ptr;
    uint64_t locator = 0; uint32_t len = 0; uint8_t *payload = NULL;
    memcpy(&locator, region + n->off_locator, sizeof(locator));
    memcpy(&len,     region + n->off_length,  sizeof(len));
    memcpy(&payload, region + n->off_data,    sizeof(payload));   /* fss:local-ptr */
    uint16_t dlc = len <= 8 ? (uint16_t)len : 8;

    /* Serialise the CanTransmit request into the FMU's Rx_Data. */
    uint8_t op_buf[OP_BUF_SIZE];
    fmi3LsBusUtilBufferInfo info;
    FMI3_LS_BUS_BUFFER_INFO_INIT(&info, op_buf, OP_BUF_SIZE);
    FMI3_LS_BUS_CAN_CREATE_OP_CAN_TRANSMIT(&info, (uint32_t)locator,
                                           /*ide=*/0, /*rtr=*/0, dlc, payload);
    if (!info.status) return FSS_SEND_NO_RECEIVER;
    size_t op_len = (size_t)FMI3_LS_BUS_BUFFER_LENGTH(&info);

    /* Deliver to the FMU + advance time (the request is queued, then drained). */
    fss_fmi_enter_event(n->fmi);
    fss_fmi_set_clock(n->fmi, VR_RX_CLOCK);
    fss_fmi_set_binary(n->fmi, VR_RX_DATA, op_buf, op_len);
    fss_fmi_advance(n->fmi, n->sim_time, FMU_STEP_SIZE);
    n->sim_time += FMU_STEP_SIZE;

    /* Harvest the frame the FMU emits on Tx (it pops one queued op per cycle). */
    int rc = FSS_SEND_NO_RECEIVER;
    if (fss_fmi_get_clock(n->fmi, VR_TX_CLOCK)) {
        const void *txop = NULL; size_t txlen = 0;
        if (fss_fmi_get_binary(n->fmi, VR_TX_DATA, &txop, &txlen) == 0 && txop &&
            txlen >= sizeof(fmi3LsBusCanOperationCanTransmit)) {
            const fmi3LsBusCanOperationCanTransmit *t = txop;

            uint8_t frame[16];
            memset(frame, 0, sizeof(frame));
            uint32_t id = (uint32_t)t->id;
            uint16_t fdlc = (uint16_t)t->dataLength;
            uint16_t ncopy = fdlc <= 8 ? fdlc : 8;
            memcpy(frame + 0, &id, 4);   /* txn::Locator */
            frame[4] = 0;                 /* can::Ide=Standard    */
            frame[5] = 0;                 /* txn::Operation=Write */
            memcpy(frame + 6, &fdlc, 2); /* txn::Length          */
            if (ncopy) memcpy(frame + 8, t->data, ncopy);

            fss_carrier_t out;
            memset(&out, 0, sizeof(out));
            out.id        = FSS_CAN_ID;
            out.data_ptr  = frame;
            out.data_size = sizeof(frame);
            out.meta_ptr  = (void *)FSS_CAN_META;
            out.meta_size = sizeof(FSS_CAN_META);
            if (n->can_tx.send)
                rc = n->can_tx.send(n->can_tx.send_ctx, &out);
        }
    }

    /* Ack the round-trip: write txn::Status = Ok (1) if the carrier has it. */
    if (n->have_status) {
        int32_t ok = 1;
        memcpy((uint8_t *)c->data_ptr + n->off_status, &ok, sizeof(ok));
    }
    return rc;
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport; (void)name;
    can_fmi_ctrl_node_t *n = (can_fmi_ctrl_node_t *)calloc(1, sizeof(*n));
    if (!n) return NULL;

    n->fmi = fss_fmi_open(FSS_FMU_PATH);
    if (!n->fmi) { free(n); return NULL; }

    long ml = fss_meta_flatten(FSS_TLM_META, FSS_TLM_META_LEN,
                               n->flat_meta, FLAT_META_CAP, &n->flat_id);
    n->cache = fss_meta_cache_create();
    if (ml > 0 && n->cache) {
        n->flat_meta_len = (uint64_t)ml;
        uint32_t sz;
        const void *m = n->flat_meta; uint64_t mlen = n->flat_meta_len;
        n->ready =
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Locator", &n->off_locator, &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Length",  &n->off_length,  &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Data",    &n->off_data,    &sz);
        n->have_status =
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Status",  &n->off_status,  &sz);
    }
    if (!n->ready) {
        fprintf(stderr, "can_fmi_ctrl: failed to flatten/resolve the TLM carrier\n");
        if (n->cache) fss_meta_cache_destroy(n->cache);
        fss_fmi_close(n->fmi); free(n); return NULL;
    }

    n->tx.self     = n;
    n->tx.receive  = tx_receive;
    /* can_tx: outbound; send/send_ctx installed by the host's bind. */
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    can_fmi_ctrl_node_t *n = (can_fmi_ctrl_node_t *)node;
    if (strcmp(endpoint_name, "tx") == 0)     return &n->tx;
    if (strcmp(endpoint_name, "can_tx") == 0) return &n->can_tx;
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    can_fmi_ctrl_node_t *n = (can_fmi_ctrl_node_t *)node;
    if (!n) return;
    if (n->cache) fss_meta_cache_destroy(n->cache);
    fss_fmi_close(n->fmi);
    free(n);
}
