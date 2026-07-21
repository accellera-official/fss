/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * shm_can.c — 2-process CAN test for the SHM transport plugin.
 *
 * Forks a SENDER (parent) and a RECEIVER (child) that share ONLY the SHM
 * segment + named semaphores created by the SHM transport — no shared process
 * memory is used for verification (the child verifies what IT received through
 * the transport).  Mirrors the spike's fork structure + the multinode host's
 * dlopen-the-transport-plugin structure.
 *
 * argv[1] = path to the fss_shm transport module (.so/.dylib).
 *
 * Each process dlopens the module and creates its OWN transport instance:
 *   CHILD  (receiver): create("") + channel("cantest", owner=1) — owns the
 *                      segment + sems; attaches a sink endpoint (TARGET); the
 *                      reader thread delivers each can::frame to the sink.
 *   PARENT (sender)  : create("") + channel("cantest", owner=0) (short retry
 *                      loop so the creator wins the race); attach a local
 *                      endpoint (INITIATOR) to the channel; send N can::frames.
 *
 * Verification (child): count == N, last id == 0x100, last byte0 == N-1.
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

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

/* Process-local record updated by the sink's receive callback (child only). */
typedef struct {
    volatile unsigned count;     /* frames received so far               */
    volatile uint32_t last_id;   /* CAN identifier of the last frame     */
    volatile uint8_t  last_b0;   /* data[0] of the last frame            */
} rx_record;

static int sink_receive(void *self, fss_carrier_t *c)
{
    rx_record *r = (rx_record *)self;
    if (c && c->data_ptr && c->data_size >= 9) {
        const uint8_t *d = (const uint8_t *)c->data_ptr;
        uint32_t id;
        memcpy(&id, d, sizeof(id));        /* CAN id at byte 0 (u32) */
        r->last_id = id;
        r->last_b0 = d[8];                 /* data[0] at byte 8      */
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
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fss_shm-module>\n", argv[0]);
        return 2;
    }
    const char *module = argv[1];

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }

    if (pid == 0) {
        /* ===== CHILD = RECEIVER ===== */
        void *dl = dlopen(module, RTLD_NOW | RTLD_LOCAL);
        if (!dl) { fprintf(stderr, "[FAIL] child dlopen: %s\n", dlerror()); _exit(1); }

        create_fn_t   create   = (create_fn_t)  dlsym(dl, "fss_transport_create");
        destroy_fn_t  destroy  = (destroy_fn_t) dlsym(dl, "fss_transport_destroy");
        set_sink_fn_t set_sink = (set_sink_fn_t)dlsym(dl, "fss_shm_set_sink");
        if (!create || !destroy || !set_sink) {
            fprintf(stderr, "[FAIL] child dlsym: %s\n", dlerror()); _exit(1);
        }

        fss_transport_t *t = create("");
        if (!t) { fprintf(stderr, "[FAIL] child create transport\n"); _exit(1); }

        /* Provision the one-way channel (owner), then attach the sink to it. */
        fss_channel_t *ch = t->channel(t->self, "cantest", 0 /*round_trip*/, 1 /*owner*/, NULL, 0);
        if (!ch) { fprintf(stderr, "[FAIL] child channel cantest\n"); destroy(t); _exit(1); }

        rx_record rec = {0};
        fss_endpoint_t sink = {0};
        sink.self    = &rec;
        sink.receive = sink_receive;
        t->attach(t->self, ch, &sink, FSS_ROLE_TARGET);
        (void)set_sink;

        /* Wait for N frames (reader thread fills rec via the sink), with a
         * timeout so a deadlock fails the test instead of hanging forever. */
        int ok = 0;
        for (int i = 0; i < 1000 && !ok; i++) {
            if (rec.count >= N_FRAMES) ok = 1;
            else msleep(5);
        }

        int pass = (rec.count == N_FRAMES &&
                    rec.last_id == 0x100 &&
                    rec.last_b0 == (uint8_t)(N_FRAMES - 1));
        if (!pass) {
            fprintf(stderr,
                "[FAIL] child: count=%u (want %d) last_id=0x%x (want 0x100) "
                "last_b0=%u (want %u)\n",
                rec.count, N_FRAMES, rec.last_id, rec.last_b0, N_FRAMES - 1);
        }

        destroy(t);
        dlclose(dl);
        _exit(pass ? 0 : 1);
    }

    /* ===== PARENT = SENDER ===== */
    void *dl = dlopen(module, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "[FAIL] parent dlopen: %s\n", dlerror()); return 1; }

    create_fn_t  create  = (create_fn_t) dlsym(dl, "fss_transport_create");
    destroy_fn_t destroy = (destroy_fn_t)dlsym(dl, "fss_transport_destroy");
    if (!create || !destroy) {
        fprintf(stderr, "[FAIL] parent dlsym: %s\n", dlerror()); return 1;
    }

    /* Create the session, then attach to the channel, retrying while the child
     * creates the segment (creator wins). */
    fss_transport_t *t = create("");
    if (!t) {
        fprintf(stderr, "[FAIL] parent create transport\n");
        dlclose(dl);
        int ws = 0; waitpid(pid, &ws, 0);
        return 1;
    }
    fss_channel_t *ch = NULL;
    for (int i = 0; i < 200 && !ch; i++) {
        ch = t->channel(t->self, "cantest", 0 /*round_trip*/, 0 /*attacher*/, NULL, 0);
        if (!ch) msleep(5);
    }
    if (!ch) {
        fprintf(stderr, "[FAIL] parent attach channel (creator never appeared)\n");
        destroy(t); dlclose(dl);
        int ws = 0; waitpid(pid, &ws, 0);
        return 1;
    }

    fss_endpoint_t ep = {0};
    if (t->attach(t->self, ch, &ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] parent bind cantest/can_rx\n");
        destroy(t); dlclose(dl);
        int ws = 0; waitpid(pid, &ws, 0);
        return 1;
    }

    /* Send N inline can::frame carriers (16-byte data region). */
    int send_err = 0;
    for (int i = 0; i < N_FRAMES; i++) {
        uint8_t buf[16];
        memset(buf, 0, sizeof(buf));
        uint32_t id  = 0x100;
        uint16_t dlc = 1;
        memcpy(buf + 0, &id, sizeof(id));   /* bus::Locator (CAN id) u32@0  */
        buf[4] = 0;                          /* can::Ide                     */
        buf[5] = 0;                          /* bus::Operation (Write)       */
        memcpy(buf + 6, &dlc, sizeof(dlc));  /* bus::Length u16@6            */
        buf[8] = (uint8_t)i;                 /* bus::Data[0] @8              */

        fss_carrier_t c;
        memset(&c, 0, sizeof(c));
        c.id        = FSS_CAN_ID;
        c.data_ptr  = buf;
        c.data_size = sizeof(buf);
        if (ep.send(ep.send_ctx, &c) != FSS_SEND_OK) { send_err = 1; break; }
    }
    if (send_err)
        fprintf(stderr, "[FAIL] parent: a send returned non-OK\n");

    int ws = 0;
    waitpid(pid, &ws, 0);
    destroy(t);
    dlclose(dl);

    int child_ok = !send_err && WIFEXITED(ws) && WEXITSTATUS(ws) == 0;
    if (child_ok) {
        printf("[OK] shm-can: %d can::frames crossed the process boundary\n", N_FRAMES);
        return 0;
    }
    fprintf(stderr, "[FAIL] shm-can: child exit status %d\n",
            WIFEXITED(ws) ? WEXITSTATUS(ws) : -1);
    return 1;
}
