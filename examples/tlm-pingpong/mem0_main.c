/*
 * mem0_main.c — target (a tiny memory) over Zenoh.
 *
 * All paths use the carrier mechanism.
 */

#include "zenoh_helpers.h"
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MEM_BYTES 0x10000

static struct {
    uint8_t           bytes[MEM_BYTES];
    int               finalising;
    pthread_mutex_t   mu;
    pthread_cond_t    cv;
} state = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
};

/* Carrier TLM handler — receives wire bytes, dispatches on layout id. */
static int
on_tlm_carrier_wire(void          *ctx,
                    const uint8_t *req_wire,
                    size_t         req_len,
                    uint8_t       *resp_wire,
                    size_t         resp_cap,
                    size_t        *resp_len)
{
    (void)ctx;
    if (req_len < 40) return -1;

    uint64_t meta_off, meta_size;
    memcpy(&meta_off,  req_wire + 24, 8);
    memcpy(&meta_size, req_wire + 32, 8);
    if (meta_off + meta_size > req_len) return -1;

    fss_layout_t *layout = fss_layout_decode_cbor(
        req_wire + meta_off, meta_size);
    if (!layout) return -1;

    fss_carrier_t req, resp;
    if (fss_carrier_from_wire(req_wire, req_len, layout, &req) != 0) {
        fss_layout_destroy(layout);
        return -1;
    }
    fss_carrier_alloc(&resp, layout);

    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();
    if (req.id == bench_tlm->id) {
        const bench_tlm_payload_t *in  = (const bench_tlm_payload_t *)req.data_ptr;
        bench_tlm_payload_t       *out = (bench_tlm_payload_t       *)resp.data_ptr;
        if (in->address + in->size <= MEM_BYTES) {
            if (in->direction == BENCH_TLM_DIR_WRITE)
                memcpy(state.bytes + in->address, in->data, in->size);
            else
                memcpy(out->data, state.bytes + in->address, in->size);
            out->status = (uint32_t)FSS_BASICS_STATUS_OK;
        } else {
            out->status = (uint32_t)FSS_BASICS_STATUS_SLAVE_ERROR;
        }
    }

    uint64_t out_len64 = 0;
    int rc = fss_carrier_to_wire(&resp, layout, resp_wire, resp_cap, &out_len64);
    *resp_len = (size_t)out_len64;

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    fss_layout_destroy(layout);
    return rc;
}

/* Carrier control handler */
static int
on_control_carrier_wire(void          *ctx,
                        const uint8_t *req_wire,
                        size_t         req_len,
                        uint8_t       *resp_wire,
                        size_t         resp_cap,
                        size_t        *resp_len)
{
    (void)ctx;
    if (req_len < 40) return -1;

    uint64_t meta_off, meta_size;
    memcpy(&meta_off,  req_wire + 24, 8);
    memcpy(&meta_size, req_wire + 32, 8);
    if (meta_off + meta_size > req_len) return -1;

    fss_layout_t *layout = fss_layout_decode_cbor(
        req_wire + meta_off, meta_size);
    if (!layout) return -1;

    fss_carrier_t req;
    if (fss_carrier_from_wire(req_wire, req_len, layout, &req) != 0) {
        fss_layout_destroy(layout);
        return -1;
    }

    if (req.id == fss_orch_layout_finalise()->id) {
        pthread_mutex_lock(&state.mu);
        state.finalising = 1;
        pthread_cond_signal(&state.cv);
        pthread_mutex_unlock(&state.mu);
    }

    const fss_layout_t *status_layout = fss_orch_layout_status();
    fss_carrier_t resp;
    fss_carrier_alloc(&resp, status_layout);
    ((fss_orch_status_payload_t *)resp.data_ptr)->status =
        (uint32_t)FSS_BASICS_STATUS_OK;

    uint64_t out_len64 = 0;
    int rc = fss_carrier_to_wire(&resp, status_layout,
                                 resp_wire, resp_cap, &out_len64);
    *resp_len = (size_t)out_len64;

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    fss_layout_destroy(layout);
    return rc;
}

int
main(int argc, char **argv)
{
    const char *node_name = (argc > 1) ? argv[1] : "mem0";

    fss_pp_session_t *s = fss_pp_open(node_name, "connect", "tcp/127.0.0.1:17447");
    if (!s) { fprintf(stderr, "[mem0] zenoh open failed\n"); return 1; }

    /* Carrier control handler */
    char k_ctrl[128]; snprintf(k_ctrl, sizeof k_ctrl, "fss/%s/control", node_name);
    fss_pp_serve_carrier(s, k_ctrl, on_control_carrier_wire, NULL, 256);

    /* Carrier TLM handler */
    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();
    size_t tlm_resp_cap = (size_t)fss_carrier_wire_size(
        &(fss_carrier_t){0}, bench_tlm) + 256;
    char k_tlm[128]; snprintf(k_tlm, sizeof k_tlm, "fss/%s/tlm-in", node_name);
    fss_pp_serve_carrier(s, k_tlm, on_tlm_carrier_wire, NULL, tlm_resp_cap);

    /* Also serve the carrier TLM on the bench key */
    char k_tlm_c[128]; snprintf(k_tlm_c, sizeof k_tlm_c, "fss/%s/tlm-carrier", node_name);
    fss_pp_serve_carrier(s, k_tlm_c, on_tlm_carrier_wire, NULL, tlm_resp_cap);

    printf("[mem0] ready, waiting\n");

    pthread_mutex_lock(&state.mu);
    while (!state.finalising) {
        pthread_cond_wait(&state.cv, &state.mu);
    }
    pthread_mutex_unlock(&state.mu);

    fss_pp_close(s);
    printf("[mem0] exit\n");
    return 0;
}
