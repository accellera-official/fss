/*
 * mem0_main.c — target (a tiny memory) over Zenoh.
 */

#include "zenoh_helpers.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/discovery.h>
#include <fss/tlm-fields.h>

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

static int
on_tlm(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)ctx;
    fss_tlm_address_t a; fss_tlm_size_t z; fss_tlm_direction_t dir;
    if (!fss_bag_get_tlm_address(req, &a)
     || !fss_bag_get_tlm_size   (req, &z)
     || !fss_bag_get_tlm_direction(req, &dir)) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_DECODE_ERROR);
        return 0;
    }
    if (a.offset + z.bytes > MEM_BYTES) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_SLAVE_ERROR);
        return 0;
    }
    if (dir == FSS_TLM_DIRECTION_WRITE) {
        const uint8_t *p; size_t plen;
        if (!fss_bag_get_tlm_payload(req, &p, &plen) || plen < z.bytes) {
            fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_DECODE_ERROR);
            return 0;
        }
        memcpy(state.bytes + a.offset, p, z.bytes);
    } else {
        fss_bag_set_tlm_payload(resp, state.bytes + a.offset, z.bytes);
    }
    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
    return 0;
}

static int
on_control(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)ctx;
    if (fss_bag_lookup(req, "fss-community:lifecycle/finalise")) {
        pthread_mutex_lock(&state.mu);
        state.finalising = 1;
        pthread_cond_signal(&state.cv);
        pthread_mutex_unlock(&state.mu);
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }
    if (fss_bag_lookup(req, "fss-community:lifecycle/initialise") ||
        fss_bag_lookup(req, "fss-community:lifecycle/start")      ||
        fss_bag_lookup(req, "fss-community:lifecycle/stop")) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }
    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_UNSUPPORTED);
    return 0;
}

int
main(int argc, char **argv)
{
    const char *node_name = (argc > 1) ? argv[1] : "mem0";

    fss_pp_session_t *s = fss_pp_open(node_name, "connect", "tcp/127.0.0.1:17447");
    if (!s) { fprintf(stderr, "[mem0] zenoh open failed\n"); return 1; }

    /* Pull bootstrap (demo) */
    fss_bag_t boot = {0};
    char k_boot[128]; snprintf(k_boot, sizeof k_boot, "fss/%s/bootstrap", node_name);
    if (fss_pp_query(s, k_boot, &(fss_bag_t){0}, &boot, 2000) == 0) {
        printf("[mem0] bootstrap received (%zu fields)\n", fss_bag_count(&boot));
    }
    fss_bag_clear(&boot);

    /* Manifest */
    fss_bag_t manifest = {0};
    fss_basics_identity_t id = { .name = node_name, .version = "0.1.0" };
    fss_bag_set_basics_identity(&manifest, &id);
    fss_disc_stream_t s_ctrl = { .purpose="fss-community:orchestration/control",
                                 .transport_name="control", .direction="in" };
    fss_disc_stream_t s_tlm  = { .purpose="fss-community:tlm-fields/bus",
                                 .transport_name="tlm-in", .direction="in" };
    fss_bag_add_disc_stream(&manifest, &s_ctrl);
    fss_bag_add_disc_stream(&manifest, &s_tlm);
    char k_man[128]; snprintf(k_man, sizeof k_man, "fss/%s/manifest", node_name);
    fss_pp_serve_static(s, k_man, &manifest);

    /* Handlers */
    char k_ctrl[128]; snprintf(k_ctrl, sizeof k_ctrl, "fss/%s/control", node_name);
    fss_pp_serve(s, k_ctrl, on_control, NULL);
    char k_tlm[128];  snprintf(k_tlm,  sizeof k_tlm,  "fss/%s/tlm-in", node_name);
    fss_pp_serve(s, k_tlm, on_tlm, NULL);

    printf("[mem0] ready, waiting\n");

    pthread_mutex_lock(&state.mu);
    while (!state.finalising) {
        pthread_cond_wait(&state.cv, &state.mu);
    }
    pthread_mutex_unlock(&state.mu);

    fss_bag_clear(&manifest);
    fss_pp_close(s);
    printf("[mem0] exit\n");
    return 0;
}
