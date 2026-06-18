/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * shm_hosted_echo.c — Phase-1 smoke test for the universal open() on SHM.
 *
 * Proves shm's open("<node>=<path>@<ep>") dlopens + fss_create's an artefact in
 * THIS process and wires its inbound endpoint as the receive sink — the
 * cross-process analogue of inproc's open() (transport_abi.h).  A round-trip
 * (-rr) channel then carries a carrier to the hosted fss_minimal_echo (which
 * increments data[0] and returns FSS_SEND_OK), and the mutated byte + status
 * are copied back over the sender's carrier (the return-path contract).
 *
 *   argv[1] = fss_shm transport module (.so/.dylib)
 *   argv[2] = fss_minimal_echo artefact module (.so/.dylib)
 *
 * Two transport instances on ONE channel, in ONE process (no fork): the RECEIVE
 * side creates the segment + hosts echo via open(); the SEND side attaches and
 * drives N synchronous round-trips.  Single-process keeps termination trivial —
 * the round-trips are synchronous, so by the time the loop ends every reply has
 * already come back.
 */
#include "fss/transport_abi.h"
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
    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) { fprintf(stderr, "[FAIL] dlsym: %s\n", dlerror()); return 1; }

    /* RECEIVE side: create the round-trip channel and HOST echo via open().
     * "echo=<path>@in" → dlopen + fss_create + wire endpoint "in" as the sink
     * (which starts the reader thread). */
    fss_transport_t *recv = create("create-rr:" CHANNEL);
    if (!recv) { fprintf(stderr, "[FAIL] create-rr\n"); dlclose(dl); return 1; }

    char open_str[600];
    snprintf(open_str, sizeof(open_str), "echo=%s@in", echo_path);
    fss_node_t *echo = recv->open(recv->self, open_str);
    if (!echo) {
        fprintf(stderr, "[FAIL] recv->open(%s)\n", open_str);
        destroy(recv); dlclose(dl); return 1;
    }

    /* SEND side: a second instance attaches to the same channel and binds. */
    fss_transport_t *send = create("attach-rr:" CHANNEL);
    if (!send) { fprintf(stderr, "[FAIL] attach-rr\n"); destroy(recv); dlclose(dl); return 1; }

    fss_endpoint_t ep;
    memset(&ep, 0, sizeof(ep));
    if (send->bind(send->self, &ep, CHANNEL "/in") != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] bind " CHANNEL "/in\n");
        destroy(send); destroy(recv); dlclose(dl); return 1;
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
    dlclose(dl);

    if (!fail) {
        printf("[OK] shm-hosted-echo: %d round-trips through an open()-hosted artefact\n",
               N_FRAMES);
        return 0;
    }
    return 1;
}
