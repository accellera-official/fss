/*
 * cpu0_main.c — initiator over Zenoh.
 */

#include "zenoh_helpers.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/discovery.h>
#include <fss/orchestration.h>
#include <fss/tlm-fields.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- shared state across handler invocations --------------------------- */

static struct {
    fss_pp_session_t *session;
    char              peer_name[64];      /* set by connect-port */
    char              peer_port[64];
    int               run_tlm;            /* signaled by start handler */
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
    fss_bag_t req = {0}, resp = {0};
    fss_tlm_address_t a = { .space = "system", .offset = addr };
    fss_tlm_size_t    z = { .bytes = 1 };
    uint8_t           data[1] = { value };
    fss_bag_set_tlm_address  (&req, &a);
    fss_bag_set_tlm_size     (&req, &z);
    fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
    fss_bag_set_tlm_payload  (&req, data, 1);

    char key[128];
    snprintf(key, sizeof key, "fss/%s/%s", state.peer_name, state.peer_port);
    fss_pp_query(state.session, key, &req, &resp, 3000);

    fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
    fss_bag_get_basics_status(&resp, &st);
    printf("[cpu0] write @0x%llx = 0x%02x → %s\n",
           (unsigned long long)addr, value, fss_basics_status_str(st));
    fss_bag_clear(&req); fss_bag_clear(&resp);
}

static void
do_one_read(uint64_t addr)
{
    fss_bag_t req = {0}, resp = {0};
    fss_tlm_address_t a = { .space = "system", .offset = addr };
    fss_tlm_size_t    z = { .bytes = 1 };
    fss_bag_set_tlm_address  (&req, &a);
    fss_bag_set_tlm_size     (&req, &z);
    fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_READ);

    char key[128];
    snprintf(key, sizeof key, "fss/%s/%s", state.peer_name, state.peer_port);
    fss_pp_query(state.session, key, &req, &resp, 3000);

    fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
    fss_bag_get_basics_status(&resp, &st);
    const uint8_t *d = NULL; size_t dl = 0;
    if (fss_bag_get_tlm_payload(&resp, &d, &dl) && dl >= 1) {
        printf("[cpu0] read  @0x%llx       → %s, value=0x%02x\n",
               (unsigned long long)addr, fss_basics_status_str(st), d[0]);
    } else {
        printf("[cpu0] read  @0x%llx       → %s (no payload)\n",
               (unsigned long long)addr, fss_basics_status_str(st));
    }
    fss_bag_clear(&req); fss_bag_clear(&resp);
}

/* ---- control handler --------------------------------------------------- */

static int
on_control(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)ctx;

    fss_orch_connect_port_t cp;
    if (fss_bag_get_orch_connect_port(req, &cp)) {
        pthread_mutex_lock(&state.mu);
        snprintf(state.peer_name, sizeof state.peer_name, "%s", cp.peer.name);
        snprintf(state.peer_port, sizeof state.peer_port, "%s", cp.peer_port);
        pthread_mutex_unlock(&state.mu);
        printf("[cpu0] connect-port: tlm-out → %s.%s\n",
               cp.peer.name, cp.peer_port);
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    if (fss_bag_lookup(req, "fss-community:lifecycle/start")) {
        /* TLM work runs on a worker thread — issuing queries from a
         * Zenoh callback thread would deadlock on the reply. */
        pthread_mutex_lock(&state.mu);
        state.run_tlm = 1;
        pthread_cond_signal(&state.cv);
        pthread_mutex_unlock(&state.mu);
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    if (fss_bag_lookup(req, "fss-community:lifecycle/finalise")) {
        pthread_mutex_lock(&state.mu);
        state.finalising = 1;
        pthread_cond_signal(&state.cv);
        pthread_mutex_unlock(&state.mu);
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    if (fss_bag_lookup(req, "fss-community:lifecycle/initialise") ||
        fss_bag_lookup(req, "fss-community:lifecycle/stop")) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_UNSUPPORTED);
    return 0;
}

/* ---- worker thread: does TLM transactions when signalled --------------- */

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

    /* Pull bootstrap (just to demonstrate; we don't strictly need it
     * for this minimal demo). */
    fss_bag_t boot = {0};
    char k_boot[128]; snprintf(k_boot, sizeof k_boot, "fss/%s/bootstrap", node_name);
    if (fss_pp_query(state.session, k_boot, &(fss_bag_t){0}, &boot, 2000) == 0) {
        fss_orch_peer_ref_t parent;
        if (fss_bag_get_orch_parent(&boot, &parent)) {
            printf("[cpu0] bootstrap: parent=%s transport=%s\n",
                   parent.name, parent.transport);
        }
    }
    fss_bag_clear(&boot);

    /* Manifest */
    fss_bag_t manifest = {0};
    fss_basics_identity_t id = { .name = node_name, .version = "0.1.0" };
    fss_bag_set_basics_identity(&manifest, &id);
    fss_disc_stream_t s_ctrl = { .purpose="fss-community:orchestration/control",
                                 .transport_name="control", .direction="in" };
    fss_disc_stream_t s_tlm  = { .purpose="fss-community:tlm-fields/bus",
                                 .transport_name="tlm-out", .direction="out" };
    fss_bag_add_disc_stream(&manifest, &s_ctrl);
    fss_bag_add_disc_stream(&manifest, &s_tlm);
    char k_man[128]; snprintf(k_man, sizeof k_man, "fss/%s/manifest", node_name);
    fss_pp_serve_static(state.session, k_man, &manifest);

    /* Control handler */
    char k_ctrl[128]; snprintf(k_ctrl, sizeof k_ctrl, "fss/%s/control", node_name);
    fss_pp_serve(state.session, k_ctrl, on_control, NULL);

    printf("[cpu0] ready, waiting for orchestrator\n");

    /* Wait until the start handler has done its work and finalise has
     * been received. */
    pthread_mutex_lock(&state.mu);
    while (!state.finalising) {
        pthread_cond_wait(&state.cv, &state.mu);
    }
    pthread_mutex_unlock(&state.mu);

    pthread_join(worker, NULL);
    fss_bag_clear(&manifest);
    fss_pp_close(state.session);
    printf("[cpu0] exit\n");
    return 0;
}
