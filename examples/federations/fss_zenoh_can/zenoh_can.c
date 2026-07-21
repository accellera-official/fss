/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * zenoh_can.c — zenoh PUB/SUB one-way test (the fan-out / immutable-carrier
 * shape).  Counterpart to fss_shm_can but over zenoh z_put → subscriber: no
 * reply, no write-back — exactly what's appropriate for can::frame.
 *
 * Forks a SUBSCRIBER (child, listens) and a PUBLISHER (parent, connects); N
 * can::frame carriers cross via the zenoh session.  The child verifies what it
 * received through the subscriber callback.
 *
 *   argv[1] = fss_zenoh transport module path.
 */
#include "fss/transport_abi.h"
#include "fss/endpoint.h"
#include "fss/known_carriers/can_id.h"   /* FSS_CAN_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

#define N_FRAMES 8
#define KEY      "fss/can"
#define ENDPOINT "tcp/127.0.0.1:17790"

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

typedef struct {
    volatile unsigned count;
    volatile uint32_t last_id;
    volatile uint8_t  last_b0;
} rx_record;

static int sink_receive(void *self, fss_carrier_t *c)
{
    rx_record *r = (rx_record *)self;
    if (c && c->data_ptr && c->data_size >= 9) {
        const uint8_t *d = (const uint8_t *)c->data_ptr;
        uint32_t id;
        memcpy(&id, d, sizeof(id));
        r->last_id = id;
        r->last_b0 = d[8];
    }
    r->count++;
    return FSS_SEND_OK;
}

static void msleep(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

int main(int argc, char *argv[])
{
    if (argc != 2) { fprintf(stderr, "usage: %s <fss_zenoh-module>\n", argv[0]); return 2; }
    const char *module = argv[1];

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }

    if (pid == 0) {
        /* ===== CHILD = SUBSCRIBER (listens) ===== */
        void *dl = dlopen(module, RTLD_NOW | RTLD_LOCAL);
        if (!dl) { fprintf(stderr, "[FAIL] child dlopen: %s\n", dlerror()); _exit(1); }
        create_fn_t   create   = (create_fn_t)  dlsym(dl, "fss_transport_create");
        destroy_fn_t  destroy  = (destroy_fn_t) dlsym(dl, "fss_transport_destroy");
        set_sink_fn_t set_sink = (set_sink_fn_t)dlsym(dl, "fss_zenoh_set_sink");
        if (!create || !destroy || !set_sink) {
            fprintf(stderr, "[FAIL] child dlsym: %s\n", dlerror()); _exit(1);
        }

        fss_transport_t *t = create("listen=" ENDPOINT);
        if (!t) { fprintf(stderr, "[FAIL] child create\n"); _exit(1); }

        /* Provision the pub/sub channel (round_trip=0), then attach the sink. */
        fss_channel_t *ch = t->channel(t->self, KEY, 0 /*round_trip*/, 1 /*owner*/, NULL, 0);
        if (!ch) { fprintf(stderr, "[FAIL] child channel " KEY "\n"); destroy(t); _exit(1); }

        rx_record rec = {0};
        fss_endpoint_t sink = {0};
        sink.self    = &rec;
        sink.receive = sink_receive;
        t->attach(t->self, ch, &sink, FSS_ROLE_TARGET);
        (void)set_sink;

        int ok = 0;
        for (int i = 0; i < 1000 && !ok; i++) {
            if (rec.count >= N_FRAMES) ok = 1; else msleep(5);
        }
        int pass = (rec.count >= N_FRAMES &&
                    rec.last_id == 0x100 &&
                    rec.last_b0 == (uint8_t)(N_FRAMES - 1));
        if (!pass)
            fprintf(stderr, "[FAIL] child: count=%u (want >=%d) last_id=0x%x last_b0=%u\n",
                    rec.count, N_FRAMES, rec.last_id, rec.last_b0);
        destroy(t);
        dlclose(dl);
        _exit(pass ? 0 : 1);
    }

    /* ===== PARENT = PUBLISHER (connects) ===== */
    void *dl = dlopen(module, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] parent dlopen: %s\n", dlerror()); return 1; }
    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) { fprintf(stderr, "[FAIL] parent dlsym\n"); return 1; }

    msleep(300);   /* let the subscriber start listening first */
    fss_transport_t *t = create("connect=" ENDPOINT);
    if (!t) {
        fprintf(stderr, "[FAIL] parent create\n");
        dlclose(dl); int ws=0; waitpid(pid,&ws,0); return 1;
    }

    /* Attach to the pub/sub channel; zenoh's medium is symmetric so owner is
     * moot, but pass owner=0 for the send side for clarity. */
    fss_channel_t *ch = t->channel(t->self, KEY, 0 /*round_trip*/, 0 /*attacher*/, NULL, 0);
    if (!ch) {
        fprintf(stderr, "[FAIL] parent channel " KEY "\n");
        destroy(t); dlclose(dl); int ws=0; waitpid(pid,&ws,0); return 1;
    }

    fss_endpoint_t ep = {0};
    if (t->attach(t->self, ch, &ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] parent bind\n");
        destroy(t); dlclose(dl); int ws=0; waitpid(pid,&ws,0); return 1;
    }

    /* Subscriber discovery is async; publish a few extra rounds so the first
     * (pre-match) puts being dropped doesn't fail the test — the subscriber
     * needs >=N, and the last frame must be index N-1, so send the final batch
     * after a short settle. */
    msleep(400);
    int send_err = 0;
    for (int round = 0; round < 3 && !send_err; round++) {
        for (int i = 0; i < N_FRAMES; i++) {
            uint8_t buf[16];
            memset(buf, 0, sizeof(buf));
            uint32_t id = 0x100; uint16_t dlc = 1;
            memcpy(buf + 0, &id, sizeof(id));
            memcpy(buf + 6, &dlc, sizeof(dlc));
            buf[8] = (uint8_t)i;
            fss_carrier_t c;
            memset(&c, 0, sizeof(c));
            c.id = FSS_CAN_ID; c.data_ptr = buf; c.data_size = sizeof(buf);
            if (ep.send(ep.send_ctx, &c) != FSS_SEND_OK) { send_err = 1; break; }
        }
        msleep(100);
    }
    if (send_err) fprintf(stderr, "[FAIL] parent: a publish returned non-OK\n");

    int ws = 0;
    waitpid(pid, &ws, 0);
    destroy(t);
    dlclose(dl);

    int child_ok = !send_err && WIFEXITED(ws) && WEXITSTATUS(ws) == 0;
    if (child_ok) {
        printf("[OK] zenoh-can: can::frames crossed via pub/sub\n");
        return 0;
    }
    fprintf(stderr, "[FAIL] zenoh-can: child exit %d\n", WIFEXITED(ws) ? WEXITSTATUS(ws) : -1);
    return 1;
}
