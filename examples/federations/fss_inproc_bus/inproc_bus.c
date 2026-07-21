/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * inproc_bus.c — multipoint (bus) test for the in-process transport (R4).
 *
 * A CAN bus is naturally multipoint: one initiator broadcasts a frame to many
 * listeners.  The 1:1 in-proc edge the agent direct-wires cannot express this;
 * the routing in-process transport can.  This test exercises the arity state
 * machine (docs/design/channel-abi-rework.md "In-process implementation states"):
 *
 *   POSITIVE — one initiator, N one-way targets on a single channel.  The first
 *     target attach is the identity fast path; the second flips the channel to a
 *     fan-out shim; every subsequent target joins the shim.  One send must reach
 *     ALL N targets.  We send N_FRAMES and assert every target counted them.
 *
 *   NEGATIVE — a ROUND-TRIP channel admits at most ONE target (D4: a write-back
 *     must return unambiguously to one originator).  The second target attach on
 *     a round-trip channel must be REFUSED.
 *
 *   argv[1] = fss_inproc transport module (.so/.dylib)
 *
 * Self-contained: the targets are bare counting sinks and the initiator is a bare
 * endpoint driven directly — no artefact .so, no placement, so the test isolates
 * the transport's multipoint routing.
 */
#include "fss/transport_abi.h"
#include "fss/endpoint.h"
#include "fss/carrier.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_TARGETS 4
#define N_FRAMES  8
#define BUS_CHANNEL "canbus"

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);

/* A bare counting sink: every carrier delivered to its receive bumps count. */
typedef struct { volatile int count; } sink_ctx;
static int sink_receive(void *self, fss_carrier_t *c)
{
    (void)c;
    ((sink_ctx *)self)->count++;
    return FSS_SEND_OK;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fss_inproc-module>\n", argv[0]);
        return 2;
    }
    void *dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", argv[1], dlerror()); return 1; }
    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) { fprintf(stderr, "[FAIL] dlsym: %s\n", dlerror()); return 1; }

    int fail = 0;

    /* ── POSITIVE: one-way bus, 1 initiator + N targets, one send reaches all ── */
    {
        fss_transport_t *t = create("");
        if (!t) { fprintf(stderr, "[FAIL] bus create\n"); dlclose(dl); return 1; }
        fss_channel_t *ch = t->channel(t->self, BUS_CHANNEL, 0 /*one-way*/, 1 /*owner*/, NULL, 0);
        if (!ch) { fprintf(stderr, "[FAIL] bus channel\n"); destroy(t); dlclose(dl); return 1; }

        sink_ctx       sc[N_TARGETS];
        fss_endpoint_t tgt[N_TARGETS];
        for (int i = 0; i < N_TARGETS; i++) {
            sc[i].count = 0;
            memset(&tgt[i], 0, sizeof(tgt[i]));
            tgt[i].self = &sc[i]; tgt[i].receive = sink_receive;
            if (t->attach(t->self, ch, &tgt[i], FSS_ROLE_TARGET) != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] attach target %d\n", i); fail = 1;
            }
        }

        fss_endpoint_t init;
        memset(&init, 0, sizeof(init));
        if (t->attach(t->self, ch, &init, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !init.send) {
            fprintf(stderr, "[FAIL] attach initiator (send=%p)\n", (void *)init.send); fail = 1;
        }

        for (int f = 0; f < N_FRAMES && !fail; f++) {
            uint8_t buf[8]; memset(buf, 0, sizeof(buf)); buf[0] = (uint8_t)f;
            fss_carrier_t c; memset(&c, 0, sizeof(c));
            c.id = 0xC0FFEE; c.data_ptr = buf; c.data_size = sizeof(buf);
            int rc = init.send(init.send_ctx, &c);
            if (rc != FSS_SEND_OK) { fprintf(stderr, "[FAIL] frame %d rc=%d\n", f, rc); fail = 1; }
        }
        for (int i = 0; i < N_TARGETS; i++) {
            if (sc[i].count != N_FRAMES) {
                fprintf(stderr, "[FAIL] target %d got %d/%d frames\n", i, sc[i].count, N_FRAMES);
                fail = 1;
            }
        }
        destroy(t);
        if (!fail)
            printf("[OK] bus fan-out: 1 initiator -> %d targets, all got %d frames\n",
                   N_TARGETS, N_FRAMES);
    }

    /* ── NEGATIVE: round-trip channel refuses a 2nd target (D4) ─────────────── */
    {
        fss_transport_t *t = create("");
        if (!t) { fprintf(stderr, "[FAIL] rr create\n"); dlclose(dl); return 1; }
        fss_channel_t *ch = t->channel(t->self, "rrbus", 1 /*round-trip*/, 1 /*owner*/, NULL, 0);
        if (!ch) { fprintf(stderr, "[FAIL] rr channel\n"); destroy(t); dlclose(dl); return 1; }

        sink_ctx sc0 = {0}, sc1 = {0};
        fss_endpoint_t t0, t1;
        memset(&t0, 0, sizeof(t0)); t0.self = &sc0; t0.receive = sink_receive;
        memset(&t1, 0, sizeof(t1)); t1.self = &sc1; t1.receive = sink_receive;

        if (t->attach(t->self, ch, &t0, FSS_ROLE_TARGET) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] rr: first target refused (should be allowed)\n"); fail = 1;
        }
        if (t->attach(t->self, ch, &t1, FSS_ROLE_TARGET) == FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] rr: 2nd target ACCEPTED (D4 violated)\n"); fail = 1;
        } else if (!fail) {
            printf("[OK] round-trip arity: 2nd target correctly refused (D4)\n");
        }
        destroy(t);
    }

    dlclose(dl);
    if (!fail) { printf("[OK] inproc-bus: multipoint fan-out + round-trip arity\n"); return 0; }
    return 1;
}
