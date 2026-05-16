/*
 * cpu0_main.c — initiator over Zenoh.
 *
 * Control stream now accepts carrier wire form (Phase C).
 * TLM stream remains bag-based (migrated in Phase B.3 bench only).
 */

#include "zenoh_helpers.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/discovery.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>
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

    fss_carrier_t req, resp;
    if (fss_carrier_from_wire(req_wire, req_len, layout, &req) != 0) {
        fss_layout_destroy(layout);
        return -1;
    }

    /* Allocate response using the status layout. */
    const fss_layout_t *status_layout = fss_orch_layout_status();
    fss_carrier_alloc(&resp, status_layout);
    fss_orch_status_payload_t *out = (fss_orch_status_payload_t *)resp.data_ptr;
    out->status = (uint32_t)FSS_BASICS_STATUS_OK;

    /* Dispatch on layout id. */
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
    /* initialise / stop: ack OK, no action needed */

    /* Serialise status response. */
    uint64_t out_len64 = 0;
    int rc = fss_carrier_to_wire(&resp, status_layout,
                                 resp_wire, resp_cap, &out_len64);
    *resp_len = (size_t)out_len64;

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    fss_layout_destroy(layout);
    return rc;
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

    /* Pull bootstrap. */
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

    /* Carrier control handler — pre-allocate a generous response cap. */
    char k_ctrl[128]; snprintf(k_ctrl, sizeof k_ctrl, "fss/%s/control", node_name);
    size_t resp_cap = 256 + sizeof(fss_orch_connect_port_t);
    fss_pp_serve_carrier(state.session, k_ctrl,
                         on_control_carrier_wire, NULL, resp_cap);

    printf("[cpu0] ready, waiting for orchestrator\n");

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
