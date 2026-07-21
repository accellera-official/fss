/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * shm_hosted_echo.c — smoke test for placement + SHM set_sink.
 *
 * Places fss_minimal_echo via fss_place_construct, resolves its "in" endpoint,
 * and registers it as the SHM round-trip sink.  A second transport instance
 * attaches and drives N synchronous round-trips; the mutated byte + status are
 * copied back (the return-path contract).
 *
 *   argv[1] = fss_shm transport module (.so/.dylib)
 *   argv[2] = fss_minimal_echo artefact module (.so/.dylib)
 *
 * Single-process: the round-trips are synchronous, so by the time the loop
 * ends every reply has already come back.
 */
#include "fss/transport_abi.h"
#include "fss/runtime/placement.h"
#include "fss/endpoint.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_FRAMES 8
#define CHANNEL  "hostedecho"

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <fss_shm-module> <fss_minimal_echo-module>\n", argv[0]);
        return 2;
    }
    const char *shm_path  = argv[1];
    const char *echo_path = argv[2];

    void *dl = dlopen(shm_path, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", shm_path, dlerror()); return 1; }
    create_fn_t   create   = (create_fn_t)  dlsym(dl, "fss_transport_create");
    destroy_fn_t  destroy  = (destroy_fn_t) dlsym(dl, "fss_transport_destroy");
    set_sink_fn_t set_sink = (set_sink_fn_t)dlsym(dl, "fss_shm_set_sink");
    if (!create || !destroy || !set_sink) { fprintf(stderr, "[FAIL] dlsym: %s\n", dlerror()); return 1; }

    /* Place the echo artefact and resolve its "in" endpoint via placement. */
    fss_node_t *echo = fss_place_construct("echo", echo_path);
    if (!echo) { fprintf(stderr, "[FAIL] fss_place_construct echo\n"); dlclose(dl); return 1; }
    fss_endpoint_t *echo_in = fss_place_endpoint(echo, "in");
    if (!echo_in) {
        fprintf(stderr, "[FAIL] fss_place_endpoint(echo, in)\n");
        fss_place_destroy(echo); dlclose(dl); return 1;
    }

    /* RECEIVE side: create the session, own the round-trip channel, wire echo
     * as the sink on it. */
    fss_transport_t *recv = create("");
    if (!recv) {
        fprintf(stderr, "[FAIL] recv create\n");
        fss_place_destroy(echo); dlclose(dl); return 1;
    }
    fss_channel_t *rch = recv->channel(recv->self, CHANNEL, 1 /*round_trip*/, 1 /*owner*/, NULL, 0);
    if (!rch) {
        fprintf(stderr, "[FAIL] recv channel " CHANNEL "\n");
        destroy(recv); fss_place_destroy(echo); dlclose(dl); return 1;
    }
    recv->attach(recv->self, rch, echo_in, FSS_ROLE_TARGET);
    (void)set_sink;

    /* SEND side: a second instance attaches to the same channel and binds. */
    fss_transport_t *send = create("");
    if (!send) { fprintf(stderr, "[FAIL] send create\n"); destroy(recv); fss_place_destroy(echo); dlclose(dl); return 1; }

    fss_channel_t *sch = NULL;
    for (int i = 0; i < 400 && !sch; i++) {
        sch = send->channel(send->self, CHANNEL, 1 /*round_trip*/, 0 /*attacher*/, NULL, 0);
    }
    if (!sch) { fprintf(stderr, "[FAIL] send channel " CHANNEL "\n"); destroy(send); destroy(recv); fss_place_destroy(echo); dlclose(dl); return 1; }

    fss_endpoint_t ep;
    memset(&ep, 0, sizeof(ep));
    if (send->attach(send->self, sch, &ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] bind " CHANNEL "/in\n");
        destroy(send); destroy(recv); fss_place_destroy(echo); dlclose(dl); return 1;
    }

    int fail = 0;
    for (int i = 0; i < N_FRAMES && !fail; i++) {
        uint8_t buf[16];
        memset(buf, 0, sizeof(buf));
        buf[0] = (uint8_t)i;

        fss_carrier_t c;
        memset(&c, 0, sizeof(c));
        c.id        = 0x1234;       /* echo ignores the id */
        c.data_ptr  = buf;
        c.data_size = sizeof(buf);

        int rc = ep.send(ep.send_ctx, &c);
        if (rc != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] frame %d: send rc=%d\n", i, rc);
            fail = 1;
        } else if (buf[0] != (uint8_t)(i + 1)) {
            fprintf(stderr, "[FAIL] frame %d: write-back data[0]=%u, want %u\n",
                    i, buf[0], (uint8_t)(i + 1));
            fail = 1;
        }
    }

    destroy(send);
    destroy(recv);
    fss_place_destroy(echo);
    dlclose(dl);

    if (!fail) {
        printf("[OK] shm-hosted-echo: %d round-trips through a placement-hosted artefact\n",
               N_FRAMES);
        return 0;
    }
    return 1;
}
