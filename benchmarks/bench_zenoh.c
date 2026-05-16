/*
 * bench_zenoh.c — TLM over Zenoh, cross-process.
 *
 * Spawns mem0 child via the in-proc-plugin's Zenoh-helper APIs,
 * runs N TLM transactions, reports.
 *
 * Note: depends on the same fss_pp_zenoh helper library used by
 * the tlm-pingpong example.
 */

#include "bench_common.h"
#include "../examples/tlm-pingpong/zenoh_helpers.h"

#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/tlm-fields.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* mem0-side handler.  Same shape as examples/tlm-pingpong/mem0_main.c
 * but stripped to the bare TLM. */
#define MEM_BYTES 0x10000

static struct {
    uint8_t bytes[MEM_BYTES];
    int     finalising;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
} mem_state = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static int
on_tlm(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)ctx;
    fss_tlm_address_t a; fss_tlm_size_t z; fss_tlm_direction_t dir;
    if (!fss_bag_get_tlm_address(req, &a)
     || !fss_bag_get_tlm_size(req, &z)
     || !fss_bag_get_tlm_direction(req, &dir)) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_DECODE_ERROR);
        return 0;
    }
    if (dir == FSS_TLM_DIRECTION_WRITE) {
        const uint8_t *p; size_t plen;
        if (fss_bag_get_tlm_payload(req, &p, &plen) && plen >= z.bytes) {
            memcpy(mem_state.bytes + a.offset, p, z.bytes);
        }
    }
    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
    return 0;
}

static int
on_control(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)ctx;
    if (fss_bag_lookup(req, "fss-community:lifecycle/finalise")) {
        pthread_mutex_lock(&mem_state.mu);
        mem_state.finalising = 1;
        pthread_cond_signal(&mem_state.cv);
        pthread_mutex_unlock(&mem_state.mu);
    }
    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
    return 0;
}

static int
run_mem_child(void)
{
    /* Parent listens on the same port; we may need to retry until
     * the parent has bound. */
    fss_pp_session_t *s = NULL;
    for (int i = 0; i < 50 && !s; i++) {
        s = fss_pp_open("mem0", "connect", "tcp/127.0.0.1:17448");
        if (!s) usleep(100000);
    }
    if (!s) return 1;

    fss_pp_serve(s, "fss/mem0/control", on_control, NULL);
    fss_pp_serve(s, "fss/mem0/tlm-in",  on_tlm, NULL);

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

    /* Wait for mem0 to be reachable (poll its control queryable). */
    int reachable = 0;
    for (int i = 0; i < 50 && !reachable; i++) {
        fss_bag_t probe = {0}, ack = {0};
        fss_bag_add(&probe, "_probe", "0.1.0", "raw", NULL, 0);
        if (fss_pp_query(s, "fss/mem0/control", &probe, &ack, 200) == 0)
            reachable = 1;
        fss_bag_clear(&probe); fss_bag_clear(&ack);
        if (!reachable) usleep(100000);
    }
    if (!reachable) { fprintf(stderr, "mem0 not reachable\n"); fss_pp_close(s); return 1; }

    uint8_t data[1] = { 0xa5 };

    /* Warm */
    for (uint64_t i = 0; i < 100; i++) {
        fss_bag_t req = {0}, resp = {0};
        fss_tlm_address_t a = { .space = "system", .offset = i & 0x3fff };
        fss_tlm_size_t    z = { .bytes = 1 };
        fss_bag_set_tlm_address(&req, &a);
        fss_bag_set_tlm_size(&req, &z);
        fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
        fss_bag_set_tlm_payload(&req, data, 1);
        fss_pp_query(s, "fss/mem0/tlm-in", &req, &resp, 1000);
        fss_bag_clear(&req); fss_bag_clear(&resp);
    }

    uint64_t start = now_ns();
    for (uint64_t i = 0; i < N; i++) {
        fss_bag_t req = {0}, resp = {0};
        fss_tlm_address_t a = { .space = "system", .offset = i & 0x3fff };
        fss_tlm_size_t    z = { .bytes = 1 };
        fss_bag_set_tlm_address(&req, &a);
        fss_bag_set_tlm_size(&req, &z);
        fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
        fss_bag_set_tlm_payload(&req, data, 1);
        fss_pp_query(s, "fss/mem0/tlm-in", &req, &resp, 1000);
        fss_bag_clear(&req); fss_bag_clear(&resp);
    }
    uint64_t elapsed = now_ns() - start;
    report("Zenoh + CBOR (cross-proc)", N, elapsed);

    /* Send finalise to mem0 so it exits cleanly. */
    fss_bag_t fin = {0}, ack = {0};
    fss_bag_add(&fin, "fss-community:lifecycle/finalise", "0.1.0", "raw", NULL, 0);
    fss_pp_query(s, "fss/mem0/control", &fin, &ack, 1000);
    fss_bag_clear(&fin); fss_bag_clear(&ack);

    fss_pp_close(s);
    return 0;
}

int
main(int argc, char **argv)
{
    /* If invoked with --child, run as the mem0 child. */
    if (argc == 2 && strcmp(argv[1], "--child") == 0) {
        return run_mem_child();
    }

    pid_t child = fork();
    if (child == 0) {
        execl(argv[0], argv[0], "--child", NULL);
        perror("execl"); _exit(1);
    }

    /* Tiny pause so the child can open its session before we start. */
    usleep(500000);

    int rc = run_initiator(20 * 1000);

    waitpid(child, NULL, 0);
    return rc;
}
