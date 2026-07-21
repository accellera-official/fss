/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * roundtrip.c — transport-agnostic 2-process REQUEST/REPLY test.
 *
 * Proves the cross-process return-path contract (transport_abi.h): a bound
 * send() is synchronous and two-way — it returns the receiver's status AND the
 * carrier's data region reflects the receiver's in-place mutation.  This is the
 * shape SystemC TLM b_transport needs (a response flows back); CAN-style
 * one-way pub/sub cannot do it.
 *
 * Transport-agnostic: the module + per-role session configs + channel name are
 * argv, so the SAME test body runs over the SHM reply-ring and over zenoh
 * query/reply.
 *   argv[1] = transport module (.so/.dylib)
 *   argv[2] = creator session config   (shm: "" ; zenoh: "listen=...")
 *   argv[3] = attacher session config  (shm: "" ; zenoh: "connect=...")
 *   argv[4] = channel name             (shm segment | zenoh key, "rttest" | "fss/rt")
 *
 * Each process create()s with its role's session config, then opens the channel
 * `argv[4]` round-trip: the child as owner (round_trip=1, owner=1), the parent
 * as attacher (round_trip=1, owner=0, retrying until the owner is up).
 *
 * Carrier (self-contained — no out-of-region pointers, so it crosses by a flat
 * copy):  byte[0] = a request tag the receiver INCREMENTS; byte[1] = a status
 * the receiver writes.  The sender asserts both came back mutated, and that
 * send()'s return code equals the receiver's status.
 *
 * RECEIVER = child (creator): registers a sink whose receive() mutates the
 * carrier bytes in place and returns a status.  SENDER = parent (attacher):
 * binds and sends, checks the write-back + returned status.
 */
#include "fss/transport_abi.h"
#include "fss/endpoint.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

#define RT_CARRIER_ID  0xABCDEF0123456789ULL
#define REQ_TAG        0x40
#define REPLY_STATUS   7        /* a distinctive non-zero status the receiver returns */

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

static void msleep(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* Receiver-side sink: mutate the carrier bytes in place and return a status.
 * byte[0] += 1 (the receiver "handled" the request); byte[1] = REPLY_STATUS. */
static int sink_receive(void *self, fss_carrier_t *c)
{
    (void)self;
    if (!c || !c->data_ptr || c->data_size < 2) return FSS_SEND_NO_RECEIVER;
    uint8_t *d = (uint8_t *)c->data_ptr;
    d[0] = (uint8_t)(d[0] + 1);
    d[1] = REPLY_STATUS;
    return REPLY_STATUS;
}

int main(int argc, char *argv[])
{
    if (argc != 5) {
        fprintf(stderr, "usage: %s <module> <creator-cfg> <attacher-cfg> <channel-name>\n",
                argv[0]);
        return 2;
    }
    const char *module    = argv[1];
    const char *creator   = argv[2];
    const char *attacher  = argv[3];
    const char *channel   = argv[4];

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }

    if (pid == 0) {
        /* ===== CHILD = RECEIVER (creator) ===== */
        void *dl = dlopen(module, RTLD_NOW | RTLD_LOCAL);
        if (!dl) { fprintf(stderr, "[FAIL] child dlopen: %s\n", dlerror()); _exit(1); }

        create_fn_t   create   = (create_fn_t)  dlsym(dl, "fss_transport_create");
        destroy_fn_t  destroy  = (destroy_fn_t) dlsym(dl, "fss_transport_destroy");
        /* set_sink symbol differs per transport; resolve either. */
        set_sink_fn_t set_sink = (set_sink_fn_t)dlsym(dl, "fss_shm_set_sink");
        if (!set_sink) set_sink = (set_sink_fn_t)dlsym(dl, "fss_zenoh_set_sink");
        if (!create || !destroy || !set_sink) {
            fprintf(stderr, "[FAIL] child dlsym: %s\n", dlerror()); _exit(1);
        }

        fss_transport_t *t = create(creator);
        if (!t) { fprintf(stderr, "[FAIL] child create transport\n"); _exit(1); }

        /* Own the round-trip channel, then attach the sink to it. */
        fss_channel_t *ch = t->channel(t->self, channel, 1 /*round_trip*/, 1 /*owner*/, NULL, 0);
        if (!ch) { fprintf(stderr, "[FAIL] child channel %s\n", channel); destroy(t); _exit(1); }

        fss_endpoint_t sink = {0};
        sink.receive = sink_receive;
        t->attach(t->self, ch, &sink, FSS_ROLE_TARGET);
        (void)set_sink;

        /* Stay alive long enough to service the request(s), then exit. */
        msleep(800);
        destroy(t);
        dlclose(dl);
        _exit(0);
    }

    /* ===== PARENT = SENDER (attacher) ===== */
    void *dl = dlopen(module, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] parent dlopen: %s\n", dlerror()); return 1; }

    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) {
        fprintf(stderr, "[FAIL] parent dlsym: %s\n", dlerror()); return 1;
    }

    /* Create the session, then attach to the channel, retrying while the child
     * sets up the receive side. */
    fss_transport_t *t = create(attacher);
    if (!t) {
        fprintf(stderr, "[FAIL] parent create transport\n");
        dlclose(dl);
        int ws = 0; waitpid(pid, &ws, 0);
        return 1;
    }
    fss_channel_t *ch = NULL;
    for (int i = 0; i < 400 && !ch; i++) {
        ch = t->channel(t->self, channel, 1 /*round_trip*/, 0 /*attacher*/, NULL, 0);
        if (!ch) msleep(5);
    }
    if (!ch) {
        fprintf(stderr, "[FAIL] parent attach channel (peer never appeared)\n");
        destroy(t); dlclose(dl);
        int ws = 0; waitpid(pid, &ws, 0);
        return 1;
    }

    fss_endpoint_t ep = {0};
    if (t->attach(t->self, ch, &ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] parent bind '%s'\n", channel);
        destroy(t); dlclose(dl);
        int ws = 0; waitpid(pid, &ws, 0);
        return 1;
    }

    /* Give the receiver a moment to declare its queryable/subscriber (zenoh
     * discovery is async; SHM is ready as soon as attach succeeds). */
    msleep(200);

    /* Send the round-trip carrier and check the write-back + returned status.
     * Retry a few times: zenoh queryable discovery may lag the first get. */
    int pass = 0;
    for (int attempt = 0; attempt < 20 && !pass; attempt++) {
        uint8_t buf[2] = { REQ_TAG, 0 };
        fss_carrier_t c;
        memset(&c, 0, sizeof(c));
        c.id        = RT_CARRIER_ID;
        c.data_ptr  = buf;
        c.data_size = sizeof(buf);

        int rc = ep.send(ep.send_ctx, &c);
        if (rc == REPLY_STATUS &&
            buf[0] == (uint8_t)(REQ_TAG + 1) &&
            buf[1] == REPLY_STATUS) {
            pass = 1;
            break;
        }
        if (attempt == 19) {
            fprintf(stderr,
                "[FAIL] round-trip: rc=%d (want %d) buf[0]=0x%x (want 0x%x) "
                "buf[1]=%u (want %u)\n",
                rc, REPLY_STATUS, buf[0], REQ_TAG + 1, buf[1], REPLY_STATUS);
        }
        msleep(50);
    }

    int ws = 0;
    waitpid(pid, &ws, 0);
    destroy(t);
    dlclose(dl);

    if (pass) {
        printf("[OK] round-trip: status + in-place write-back crossed the boundary\n");
        return 0;
    }
    return 1;
}
