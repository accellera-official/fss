/*
 * can_fmi_rx.c — FSS artefact module: wraps the can_target FMU as an FSS node.
 *
 * Owns ALL CAN-specific logic: FMI-LS-BUS CanTransmit serialisation,
 * VR constants, carrier parsing, and self-check.  Uses the generic
 * languages/fmi binding (fss_fmi_t) for the FMI-3.0 mechanics.
 *
 * Exports the FSS artefact ABI: fss_create / fss_get_endpoint / fss_destroy.
 *
 * The FMU shared-library path is baked in at compile time via:
 *   FSS_FMU_PATH="$<TARGET_FILE:can_target>"
 * (set by CMakeLists.txt; the artefact is built with a dependency on can_target).
 *
 * Endpoint "can_rx" accepts can::frame carriers and delivers them to the
 * can_target FMU using the FMI-LS-BUS low-cut CAN protocol.
 */

/* Generic FMI-3.0 binding. */
#include "fmi.h"

/* FMI-LS-BUS CAN serialisation utilities. */
#include "fmi3LsBusUtil.h"
#include "fmi3LsBusUtilCan.h"

/* FSS ABI + carrier types. */
#include "fss/artefact_abi.h"
#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/transport_abi.h"

/* FSS CAN carrier id. */
#include "fss/known_carriers/can_id.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FSS_FMU_PATH
#  error "FSS_FMU_PATH must be set by CMake (target_compile_definitions)"
#endif

/* ------------------------------------------------------------------ */
/* VR constants — can_target FMU.                                     */
/* (First increment: fixed.  Generic VR discovery from               */
/* modelDescription.xml is a later increment.)                        */
/* ------------------------------------------------------------------ */
#define VR_RX_DATA   1u
#define VR_RX_CLOCK  2u
#define VR_LAST_ID   3u
#define VR_RX_COUNT  4u

#define FMU_STEP_SIZE 0.001   /* seconds: one step per delivered frame */
#define OP_BUF_SIZE   256     /* CanTransmit op is ≤ ~20 bytes for classic CAN */

/* ------------------------------------------------------------------ */
/* Per-node state                                                     */
/* ------------------------------------------------------------------ */
typedef struct {
    fss_fmi_t      *fmi;
    fss_endpoint_t  can_rx;     /* the single FSS endpoint */
    double          sim_time;   /* current simulation time */
    uint64_t        rx_mirror;  /* mirror of the FMU's RxCount */
} can_fmi_rx_node_t;

/* ------------------------------------------------------------------ */
/* CAN-receiver endpoint: receive() callback                         */
/*                                                                   */
/* 1. Validate carrier: FSS_CAN_ID + non-NULL 16-byte data_ptr.      */
/* 2. Parse inline can::frame (frame.jsonnet layout):                */
/*      @0  u32  id   (txn::Locator)                                 */
/*      @4  u8   ide  (can::Ide)                                     */
/*      @5  u8   rtr  (txn::Operation: Write=0=data, Read=1=remote)  */
/*      @6  u16  dlc  (txn::Length)                                  */
/*      @8  [8]  data (txn::Data inline)                             */
/* 3. Serialise a CanTransmit op into a local buffer.                */
/* 4. Deliver to FMU (FMI-3.0 event-mode sequence):                 */
/*      fss_fmi_enter_event(fmi)                                     */
/*      fss_fmi_set_clock(fmi, VR_RX_CLOCK)                          */
/*      fss_fmi_set_binary(fmi, VR_RX_DATA, opbuf, oplen)            */
/*      fss_fmi_advance(fmi, t, dt)  [UDS + EnterStep + DoStep]      */
/* 5. Self-check: RxCount incremented AND LastId == id.              */
/* ------------------------------------------------------------------ */
static int can_rx_receive(void *self, fss_carrier_t *carrier)
{
    can_fmi_rx_node_t *n = (can_fmi_rx_node_t *)self;

    /* 1. Validate carrier. */
    if (!carrier || carrier->id != FSS_CAN_ID || !carrier->data_ptr ||
        carrier->data_size < 16)
        return FSS_SEND_NO_RECEIVER;

    /* 2. Parse inline can::frame. */
    const uint8_t *buf = (const uint8_t *)carrier->data_ptr;
    uint32_t id;  memcpy(&id,  buf + 0, 4);
    uint8_t  ide = buf[4];
    uint8_t  rtr = buf[5];
    uint16_t dlc; memcpy(&dlc, buf + 6, 2);
    const uint8_t *data = buf + 8;

    if (dlc > 8) dlc = 8;  /* classic CAN max 8 bytes */

    /* 3. Serialise CanTransmit into a local buffer. */
    uint8_t op_buf[OP_BUF_SIZE];
    fmi3LsBusUtilBufferInfo info;
    FMI3_LS_BUS_BUFFER_INFO_INIT(&info, op_buf, OP_BUF_SIZE);
    FMI3_LS_BUS_CAN_CREATE_OP_CAN_TRANSMIT(&info, id, ide, rtr, dlc, data);
    if (!info.status) {
        fprintf(stderr, "can_fmi_rx: CanTransmit serialisation failed\n");
        return FSS_SEND_NO_RECEIVER;
    }
    size_t op_len = (size_t)FMI3_LS_BUS_BUFFER_LENGTH(&info);

    /* 4. Deliver to the FMU (must set clock/binary while in event mode). */
    fss_fmi_enter_event(n->fmi);
    fss_fmi_set_clock(n->fmi, VR_RX_CLOCK);
    fss_fmi_set_binary(n->fmi, VR_RX_DATA, op_buf, op_len);
    fss_fmi_advance(n->fmi, n->sim_time, FMU_STEP_SIZE);
    n->sim_time += FMU_STEP_SIZE;

    /* 5. Self-check: RxCount must have incremented and LastId must match. */
    uint64_t rx_count = fss_fmi_get_u64(n->fmi, VR_RX_COUNT);
    uint32_t last_id  = fss_fmi_get_u32(n->fmi, VR_LAST_ID);

    if (rx_count != n->rx_mirror + 1u) {
        fprintf(stderr, "can_fmi_rx: RxCount not incremented (expected %llu got %llu)\n",
                (unsigned long long)(n->rx_mirror + 1u),
                (unsigned long long)rx_count);
        return 3;
    }
    if (last_id != id) {
        fprintf(stderr, "can_fmi_rx: LastId mismatch (expected 0x%X got 0x%X)\n",
                (unsigned)id, (unsigned)last_id);
        return 4;
    }

    n->rx_mirror = rx_count;
    return FSS_SEND_OK;
}

/* ------------------------------------------------------------------ */
/* FSS artefact ABI                                                  */
/* ------------------------------------------------------------------ */

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *transport, const char *name)
{
    (void)transport; (void)name;

    can_fmi_rx_node_t *n = (can_fmi_rx_node_t *)calloc(1, sizeof(*n));
    if (!n) return NULL;

    n->fmi = fss_fmi_open(FSS_FMU_PATH);
    if (!n->fmi) { free(n); return NULL; }

    /* Wire up the FSS endpoint. */
    n->can_rx.self     = n;
    n->can_rx.receive  = can_rx_receive;
    n->can_rx.send     = NULL;
    n->can_rx.send_ctx = NULL;

    n->sim_time  = 0.0;
    n->rx_mirror = 0;
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node,
                                            const char *endpoint_name)
{
    can_fmi_rx_node_t *n = (can_fmi_rx_node_t *)node;
    if (strcmp(endpoint_name, "can_rx") == 0)
        return &n->can_rx;
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    can_fmi_rx_node_t *n = (can_fmi_rx_node_t *)node;
    if (!n) return;
    fss_fmi_close(n->fmi);
    free(n);
}
