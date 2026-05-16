/*
 * bench_zenoh.c — TLM over Zenoh, cross-process, carrier wire form.
 *
 * Spawns mem0 child, runs N TLM transactions via carrier wire form,
 * reports.
 */

#include "bench_common.h"
#include "../examples/tlm-pingpong/zenoh_helpers.h"
#include "../examples/in-proc-plugin/include/fss_plugin.h"

#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MEM_BYTES 0x10000

static struct {
    uint8_t bytes[MEM_BYTES];
    int     finalising;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
} mem_state = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

/* Carrier TLM handler for the mem0 child side. */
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
                memcpy(mem_state.bytes + in->address, in->data, in->size);
            else
                memcpy(out->data, mem_state.bytes + in->address, in->size);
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

/* Carrier control handler for the mem0 child side. */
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
        pthread_mutex_lock(&mem_state.mu);
        mem_state.finalising = 1;
        pthread_cond_signal(&mem_state.cv);
        pthread_mutex_unlock(&mem_state.mu);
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

static int
run_mem_child(void)
{
    fss_pp_session_t *s = NULL;
    for (int i = 0; i < 50 && !s; i++) {
        s = fss_pp_open("mem0", "connect", "tcp/127.0.0.1:17448");
        if (!s) usleep(100000);
    }
    if (!s) return 1;

    fss_pp_serve_carrier(s, "fss/mem0/control",
                         on_control_carrier_wire, NULL, 256);

    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();
    size_t resp_cap = (size_t)fss_carrier_wire_size(
        &(fss_carrier_t){0}, bench_tlm) + 256;
    fss_pp_serve_carrier(s, "fss/mem0/tlm-carrier",
                         on_tlm_carrier_wire, NULL, resp_cap);

    pthread_mutex_lock(&mem_state.mu);
    while (!mem_state.finalising) pthread_cond_wait(&mem_state.cv, &mem_state.mu);
    pthread_mutex_unlock(&mem_state.mu);

    fss_pp_close(s);
    return 0;
}

static int
run_initiator(uint64_t N)
{
    fss_pp_session_t *s = fss_pp_open("cpu0", "listen", "tcp/127.0.0.1:17448");
    if (!s) return 1;

    /* Wait for mem0 to be reachable. */
    int reachable = 0;
    for (int i = 0; i < 50 && !reachable; i++) {
        const fss_layout_t *layout = fss_orch_layout_initialise();
        fss_carrier_t req, resp;
        fss_carrier_alloc(&req,  layout);
        fss_carrier_alloc(&resp, layout);
        if (fss_pp_query_carrier(s, "fss/mem0/control",
                                 &req, layout, &resp, 200) == 0)
            reachable = 1;
        fss_carrier_free(&req);
        fss_carrier_free(&resp);
        if (!reachable) usleep(100000);
    }
    if (!reachable) { fprintf(stderr, "mem0 not reachable\n"); fss_pp_close(s); return 1; }

    uint8_t data[1] = { 0xa5 };

    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);
    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_WRITE;
    p->data[0]   = data[0];

    /* Warm */
    for (uint64_t i = 0; i < 100; i++) {
        p->address = i & 0x3fff;
        fss_pp_query_carrier(s, "fss/mem0/tlm-carrier",
                             &req, layout, &resp, 1000);
    }

    uint64_t start = now_ns();
    for (uint64_t i = 0; i < N; i++) {
        p->address = i & 0x3fff;
        fss_pp_query_carrier(s, "fss/mem0/tlm-carrier",
                             &req, layout, &resp, 1000);
    }
    uint64_t elapsed = now_ns() - start;
    report("Zenoh + carrier wire form (cross-proc)", N, elapsed);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);

    /* Send finalise to mem0. */
    const fss_layout_t *fin_layout = fss_orch_layout_finalise();
    fss_carrier_t fin_req, fin_resp;
    fss_carrier_alloc(&fin_req,  fin_layout);
    fss_carrier_alloc(&fin_resp, fin_layout);
    fss_pp_query_carrier(s, "fss/mem0/control",
                         &fin_req, fin_layout, &fin_resp, 1000);
    fss_carrier_free(&fin_req);
    fss_carrier_free(&fin_resp);

    fss_pp_close(s);
    return 0;
}

int
main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--child") == 0) {
        return run_mem_child();
    }

    pid_t child = fork();
    if (child == 0) {
        execl(argv[0], argv[0], "--child", NULL);
        perror("execl"); _exit(1);
    }

    usleep(500000);

    int rc = run_initiator(20 * 1000);

    waitpid(child, NULL, 0);
    return rc;
}
