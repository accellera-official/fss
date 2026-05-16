/*
 * cpu0_main.c — initiator over Zenoh.
 *
 * All paths use the carrier mechanism.
 */

#include "zenoh_helpers.h"
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>
#include <fss/orchestration.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- shared state across handler invocations --------------------------- */

static struct {
    fss_pp_session_t *session;
    char              peer_name[64];
    char              peer_port[64];
    int               run_tlm;
    int               finalising;
    pthread_mutex_t   mu;
    pthread_cond_t    cv;
} state = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
};

/* ---- TLM activity ------------------------------------------------------ */

static void
do_one_write(uint64_t addr, uint8_t value)
{
    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();
    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->address   = addr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_WRITE;
    p->data[0]   = value;

    char key[128];
    snprintf(key, sizeof key, "fss/%s/%s", state.peer_name, state.peer_port);
    fss_pp_query_carrier(state.session, key, &req, layout, &resp, 3000);

    const bench_tlm_payload_t *r = (const bench_tlm_payload_t *)resp.data_ptr;
    printf("[cpu0] write @0x%llx = 0x%02x → status=%u\n",
           (unsigned long long)addr, value, r ? r->status : 0xffffffff);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
}

static void
do_one_read(uint64_t addr)
{
    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();
    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->address   = addr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_READ;

    char key[128];
    snprintf(key, sizeof key, "fss/%s/%s", state.peer_name, state.peer_port);
    fss_pp_query_carrier(state.session, key, &req, layout, &resp, 3000);

    const bench_tlm_payload_t *r = (const bench_tlm_payload_t *)resp.data_ptr;
    printf("[cpu0] read  @0x%llx       → status=%u, value=0x%02x\n",
           (unsigned long long)addr,
           r ? r->status : 0xffffffff,
           r ? r->data[0] : 0);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
}

/* ---- carrier control handler ------------------------------------------- */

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

    const fss_layout_t *status_layout = fss_orch_layout_status();
    fss_carrier_t resp;
    fss_carrier_alloc(&resp, status_layout);
    fss_orch_status_payload_t *out = (fss_orch_status_payload_t *)resp.data_ptr;
    out->status = (uint32_t)FSS_BASICS_STATUS_OK;

    if (req.id == fss_orch_layout_connect_port()->id) {
        const fss_orch_connect_port_t *cp =
            (const fss_orch_connect_port_t *)req.data_ptr;
        pthread_mutex_lock(&state.mu);
        snprintf(state.peer_name, sizeof state.peer_name, "%s", cp->peer.name);
        snprintf(state.peer_port, sizeof state.peer_port, "%s", cp->peer_port);
        pthread_mutex_unlock(&state.mu);
        printf("[cpu0] connect-port: tlm-out → %s.%s\n",
               cp->peer.name, cp->peer_port);
    } else if (req.id == fss_orch_layout_start()->id) {
        pthread_mutex_lock(&state.mu);
        state.run_tlm = 1;
        pthread_cond_signal(&state.cv);
        pthread_mutex_unlock(&state.mu);
    } else if (req.id == fss_orch_layout_finalise()->id) {
        pthread_mutex_lock(&state.mu);
        state.finalising = 1;
        pthread_cond_signal(&state.cv);
        pthread_mutex_unlock(&state.mu);
    }

    uint64_t out_len64 = 0;
    int rc = fss_carrier_to_wire(&resp, status_layout,
                                 resp_wire, resp_cap, &out_len64);
    *resp_len = (size_t)out_len64;

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    fss_layout_destroy(layout);
    return rc;
}

/* ---- worker thread ----------------------------------------------------- */

static void *
tlm_worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&state.mu);
    while (!state.run_tlm && !state.finalising) {
        pthread_cond_wait(&state.cv, &state.mu);
    }
    int run = state.run_tlm;
    pthread_mutex_unlock(&state.mu);

    if (run) {
        printf("[cpu0] running TLM\n");
        for (int i = 0; i < 4; i++) do_one_write(0x1000 + i, 0xa0 + i);
        for (int i = 0; i < 4; i++) do_one_read (0x1000 + i);
    }
    return NULL;
}

/* ---- main -------------------------------------------------------------- */

int
main(int argc, char **argv)
{
    const char *node_name = (argc > 1) ? argv[1] : "cpu0";

    state.session = fss_pp_open(node_name, "connect", "tcp/127.0.0.1:17447");
    if (!state.session) { fprintf(stderr, "[cpu0] zenoh open failed\n"); return 1; }

    pthread_t worker;
    pthread_create(&worker, NULL, tlm_worker, NULL);

    /* Carrier control handler */
    char k_ctrl[128]; snprintf(k_ctrl, sizeof k_ctrl, "fss/%s/control", node_name);
    size_t resp_cap = 256 + sizeof(fss_orch_connect_port_t);
    fss_pp_serve_carrier(state.session, k_ctrl,
                         on_control_carrier_wire, NULL, resp_cap);

    /* Also register a carrier TLM handler for the bench variant */
    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();
    (void)bench_tlm;

    printf("[cpu0] ready, waiting for orchestrator\n");

    pthread_mutex_lock(&state.mu);
    while (!state.finalising) {
        pthread_cond_wait(&state.cv, &state.mu);
    }
    pthread_mutex_unlock(&state.mu);

    pthread_join(worker, NULL);
    fss_pp_close(state.session);
    printf("[cpu0] exit\n");
    return 0;
}
