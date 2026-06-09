/*
 * can_fmi_tx.c — FSS artefact: the faithful CAN initiator wrapping the
 * can_initiator FMU (FMI-3.0 / FMI-LS-BUS CAN sender).
 *
 * The FMI counterpart of fss_can_initiator_{systemc,rust,python}.  On Started it
 * drives the FMU's periodic Tx_Clock, harvests each emitted CanTransmit op from
 * Tx_Data (get_clock + get_binary on the generic languages/fmi binding), and
 * maps it to a flat tlm::transaction TX register-WRITE (Locator = CAN id,
 * Data = payload, Length = dlc) emitted one-way on "socket".  The FMU is the
 * transmit-request *source*; the controller downstream derives the can::frame.
 *
 * A non-C++ artefact can't build a live C++ generic payload, so it authors the
 * FLAT wire form: it flattens the live FSS_TLM_META once (fss_meta_flatten,
 * dropping core::TypeId) to obtain the flat id + meta, and resolves the field
 * offsets by qname (fss_meta_resolve) — no hand-copied layout.  txn::Data is an
 * fss:local-ptr pointing at a node-owned payload buffer (an in-proc peer derefs
 * it; a wire transport inlines it), valid across the synchronous send.
 *
 * Owns ALL CAN/TLM-specific logic; the generic fss_fmi_t binding provides only
 * the FMI-3.0 mechanics.  Endpoints: "socket" (outbound) + "fss/sim" (start).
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
#include "fss/c/meta.h"                  /* fss_meta_flatten / fss_meta_resolve   */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FSS_FMU_PATH
#  error "FSS_FMU_PATH must be set by CMake (target_compile_definitions)"
#endif

/* VR constants — can_initiator FMU (see its modelDescription.xml). */
#define VR_TX_DATA   1u
#define VR_TX_CLOCK  2u
#define VR_TX_COUNT  3u

#define FRAMES        16
#define FMU_STEP_SIZE 0.001          /* seconds per Tx_Clock tick */
#define SIM_STARTED   2u             /* sim::EventCode::Started @0 */
#define GP_BYTES      72             /* covers every flat field offset */
#define FLAT_META_CAP 2048

typedef struct {
    fss_fmi_t        *fmi;
    fss_endpoint_t    socket;        /* outbound: flat tlm::transaction TX-writes */
    fss_endpoint_t    sim;           /* fss/sim control port (start hook)         */
    double            sim_time;

    uint8_t           flat_meta[FLAT_META_CAP];
    uint64_t          flat_meta_len;
    uint64_t          flat_id;
    uint32_t          off_locator, off_operation, off_length, off_data, off_sw;
    int               offsets_ok;

    uint8_t           gp[GP_BYTES];  /* reused flat-carrier data region    */
    uint8_t           payload[8];    /* reused payload (Data points here)  */
    fss_meta_cache_t *cache;
} can_fmi_tx_node_t;

/* Build a flat tlm::transaction register-WRITE for (id, dlc, payload) and emit
 * it one-way on "socket".  Returns the downstream send status. */
static int emit_tlm_write(can_fmi_tx_node_t *n, uint32_t id, uint16_t dlc,
                          const uint8_t *payload)
{
    uint16_t ncopy = dlc <= 8 ? dlc : 8;
    memset(n->gp, 0, GP_BYTES);
    memset(n->payload, 0, sizeof(n->payload));
    if (payload && ncopy) memcpy(n->payload, payload, ncopy);

    uint64_t locator = id;
    uint32_t op = 1;          /* txn::Operation = Write */
    uint32_t len = dlc;
    void    *pp = n->payload; /* txn::Data (fss:local-ptr) */
    memcpy(n->gp + n->off_locator,   &locator, sizeof(locator));
    memcpy(n->gp + n->off_operation, &op,      sizeof(op));
    memcpy(n->gp + n->off_length,    &len,     sizeof(len));
    memcpy(n->gp + n->off_data,      &pp,      sizeof(pp));
    memcpy(n->gp + n->off_sw,        &len,     sizeof(len));  /* StreamingWidth */

    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id        = n->flat_id;
    c.data_ptr  = n->gp;
    c.data_size = GP_BYTES;
    c.meta_ptr  = n->flat_meta;
    c.meta_size = n->flat_meta_len;

    if (n->socket.send)
        return n->socket.send(n->socket.send_ctx, &c);
    return FSS_SEND_NO_RECEIVER;   /* not bound yet */
}

/* fss/sim: on Started, drive the FMU and emit N TX-writes. */
static int sim_receive(void *self, fss_carrier_t *c)
{
    can_fmi_tx_node_t *n = (can_fmi_tx_node_t *)self;
    if (!c || !c->data_ptr || c->data_size < 4) return FSS_SEND_OK;
    uint32_t code; memcpy(&code, c->data_ptr, 4);
    if (code != SIM_STARTED || !n->offsets_ok) return FSS_SEND_OK;

    for (int i = 0; i < FRAMES; ++i) {
        /* One event→step cycle: UpdateDiscreteStates serialises the next
         * CanTransmit op into Tx_Data and activates Tx_Clock; then advance. */
        fss_fmi_enter_event(n->fmi);
        fss_fmi_advance(n->fmi, n->sim_time, FMU_STEP_SIZE);
        n->sim_time += FMU_STEP_SIZE;

        if (!fss_fmi_get_clock(n->fmi, VR_TX_CLOCK)) continue;   /* no frame */
        const void *op = NULL; size_t oplen = 0;
        if (fss_fmi_get_binary(n->fmi, VR_TX_DATA, &op, &oplen) != 0 || !op ||
            oplen < sizeof(fmi3LsBusCanOperationCanTransmit))
            continue;

        const fmi3LsBusCanOperationCanTransmit *t = op;   /* packed LS-BUS op */
        emit_tlm_write(n, (uint32_t)t->id, (uint16_t)t->dataLength, t->data);
    }
    return FSS_SEND_OK;
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport; (void)name;
    can_fmi_tx_node_t *n = (can_fmi_tx_node_t *)calloc(1, sizeof(*n));
    if (!n) return NULL;

    n->fmi = fss_fmi_open(FSS_FMU_PATH);
    if (!n->fmi) { free(n); return NULL; }

    /* Derive the flat carrier (drop core::TypeId, re-hash) once, then resolve
     * the field offsets by qname — same form a wire transport produces. */
    long ml = fss_meta_flatten(FSS_TLM_META, FSS_TLM_META_LEN,
                               n->flat_meta, FLAT_META_CAP, &n->flat_id);
    n->cache = fss_meta_cache_create();
    if (ml > 0 && n->cache) {
        n->flat_meta_len = (uint64_t)ml;
        uint32_t sz;
        const void *m = n->flat_meta; uint64_t mlen = n->flat_meta_len;
        n->offsets_ok =
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Locator",   &n->off_locator,   &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Operation", &n->off_operation, &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Length",    &n->off_length,    &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::Data",      &n->off_data,      &sz) &&
            fss_meta_resolve(n->cache, n->flat_id, m, mlen, "txn::StreamingWidth", &n->off_sw,   &sz);
    }
    if (!n->offsets_ok) {
        fprintf(stderr, "can_fmi_tx: failed to flatten/resolve the TLM carrier\n");
        if (n->cache) fss_meta_cache_destroy(n->cache);
        fss_fmi_close(n->fmi); free(n); return NULL;
    }

    n->socket.self = n;   /* outbound: receive null; send installed at bind */
    n->sim.self    = n;
    n->sim.receive = sim_receive;
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    can_fmi_tx_node_t *n = (can_fmi_tx_node_t *)node;
    if (strcmp(endpoint_name, "socket") == 0)  return &n->socket;
    if (strcmp(endpoint_name, "fss/sim") == 0) return &n->sim;
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    can_fmi_tx_node_t *n = (can_fmi_tx_node_t *)node;
    if (!n) return;
    if (n->cache) fss_meta_cache_destroy(n->cache);
    fss_fmi_close(n->fmi);
    free(n);
}
