/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * tlm_over_shm.c — a real TLM b_transport crossing a process boundary over SHM,
 * with the pointer payload (bus::Data) inlined by the generic carrier serializer
 * (fss/c/wire.h).  The SHM counterpart of fss_tlm_over_wire (zenoh): the proof
 * that pointer-carriers federate over the shared-memory reply-ring once SHM
 * serialises/deserialises and applies the reply.
 *
 * Two processes share only the SHM segment + named sems:
 *   CHILD  = TARGET (creator).  Loads the SystemC memory artefact via in-proc,
 *            drives it to Started, resolves its TLM target endpoint ("socket"),
 *            and registers it as the SHM round-trip sink.  Each delivered carrier
 *            is deserialised then run as a b_transport on the model.
 *   PARENT = INITIATOR (attacher).  Binds the -rr channel and sends two flat TLM
 *            carriers: WRITE 0xDEADBEEF @0, then READ @0.  Asserts the read
 *            returns the written bytes with Ok status — the write mutated the
 *            model's memory (a real b_transport ran across SHM) and the read data
 *            came back inlined + applied over the caller's buffer.
 *
 *   argv[1] = fss_shm module    argv[2] = fss_inproc module
 *   argv[3] = memory artefact dylib
 */
#include "fss/transport_abi.h"
#include "fss/runtime/placement.h"
#include "fss/endpoint.h"
#include "fss/known_carriers/tlm_id.h"   /* FSS_TLM_ID / FSS_TLM_META */
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

/* Flat txn layout (known_carriers/tlm/transaction.jsonnet). */
enum {
    OFF_TYPEID = 0, OFF_ADDRESS = 8, OFF_COMMAND = 16, OFF_DATA = 24,
    OFF_LENGTH = 32, OFF_STATUS = 36, OFF_DMI = 40, OFF_BE = 48,
    OFF_BE_LEN = 56, OFF_STREAMING = 60, OFF_GPOPT = 64, TLM_REGION = 72,
};
enum { CMD_READ = 0, CMD_WRITE = 1 };
enum { TLM_OK = 1 };
#define CHANNEL "tlmshm"

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

static void msleep(long ms) { struct timespec t = { ms/1000, (ms%1000)*1000000L }; nanosleep(&t, NULL); }

/* Build the complete (live-layout) TLM carrier; SHM flattens it on transmit
 * (drops the core::TypeId slot, inlines bus::Data, re-hashes to the flat id). */
static void build_txn(uint8_t *region, uint8_t *payload, uint32_t cmd,
                      uint64_t addr, uint32_t len, fss_carrier_t *c) {
    memset(region, 0, TLM_REGION);
    memcpy(region + OFF_ADDRESS, &addr, sizeof(addr));
    memcpy(region + OFF_COMMAND, &cmd,  sizeof(cmd));
    memcpy(region + OFF_LENGTH,  &len,  sizeof(len));
    uint8_t *pp = payload;
    memcpy(region + OFF_DATA, &pp, sizeof(pp));   /* bus::Data local-ptr */
    memset(c, 0, sizeof(*c));
    c->id        = FSS_TLM_ID;
    c->data_ptr  = region;
    c->data_size = TLM_REGION;
    c->meta_ptr  = (void *)FSS_TLM_META;
    c->meta_size = FSS_TLM_META_LEN;
}

static void start_artefact(const char *sim_locator) {
    uint8_t buf[4]; uint32_t code = 2; memcpy(buf, &code, 4);   /* Started */
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = buf; c.data_size = 4;
    c.meta_ptr = (void *)FSS_SIM_META; c.meta_size = FSS_SIM_META_LEN;
    fss_endpoint_t *ep = fss_place_resolve(sim_locator);
    if (ep && ep->receive) ep->receive(ep->self, &c);
}

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "usage: %s <fss_shm> <fss_inproc> <memory-dylib>\n", argv[0]);
        return 2;
    }
    const char *smod = argv[1], *imod = argv[2], *mem = argv[3];

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }

    if (pid == 0) {
        /* ===== CHILD = TARGET (creator) ===== */
        void *sdl = dlopen(smod, RTLD_NOW | RTLD_LOCAL);
        void *idl = dlopen(imod, RTLD_NOW | RTLD_LOCAL);
        if (!sdl || !idl) { fprintf(stderr, "[FAIL] child dlopen\n"); _exit(1); }

        create_fn_t   screate  = (create_fn_t)  dlsym(sdl, "fss_transport_create");
        destroy_fn_t  sdestroy = (destroy_fn_t) dlsym(sdl, "fss_transport_destroy");
        set_sink_fn_t set_sink = (set_sink_fn_t)dlsym(sdl, "fss_shm_set_sink");
        create_fn_t   icreate  = (create_fn_t)  dlsym(idl, "fss_transport_create");
        destroy_fn_t  idestroy = (destroy_fn_t) dlsym(idl, "fss_transport_destroy");
        if (!screate || !set_sink || !icreate) { fprintf(stderr, "[FAIL] child dlsym\n"); _exit(1); }

        fss_transport_t *it = icreate(NULL);
        fss_node_t *node = fss_place_construct("mem", mem);
        if (!node) { fprintf(stderr, "[FAIL] child open memory artefact\n"); _exit(1); }

        fss_endpoint_t *tgt = fss_place_endpoint(node, "socket");
        start_artefact("mem/fss/sim");
        if (!tgt) { fprintf(stderr, "[FAIL] child get_endpoint(socket)\n"); _exit(1); }

        fss_transport_t *st = screate("");
        if (!st) { fprintf(stderr, "[FAIL] child shm create\n"); _exit(1); }
        fss_channel_t *sch = st->channel(st->self, CHANNEL, 1 /*round_trip*/, 1 /*owner*/, NULL, 0);
        if (!sch) { fprintf(stderr, "[FAIL] child shm channel " CHANNEL "\n"); _exit(1); }
        st->attach(st->self, sch, tgt, FSS_ROLE_TARGET);
        (void)set_sink;

        msleep(1500);
        sdestroy(st);
        fss_place_destroy(node);
        if (idestroy) idestroy(it);
        _exit(0);
    }

    /* ===== PARENT = INITIATOR (attacher) ===== */
    void *sdl = dlopen(smod, RTLD_NOW | RTLD_LOCAL);
    if (!sdl) { fprintf(stderr, "[FAIL] parent dlopen\n"); return 1; }
    create_fn_t  screate  = (create_fn_t) dlsym(sdl, "fss_transport_create");
    destroy_fn_t sdestroy = (destroy_fn_t)dlsym(sdl, "fss_transport_destroy");

    /* Create the session, then attach to the round-trip channel, retrying while
     * the child creates the segment (creator wins). */
    fss_transport_t *st = screate("");
    if (!st) { fprintf(stderr, "[FAIL] parent shm create\n"); int ws; waitpid(pid,&ws,0); return 1; }
    fss_channel_t *sch = NULL;
    for (int i = 0; i < 400 && !sch; i++) {
        sch = st->channel(st->self, CHANNEL, 1 /*round_trip*/, 0 /*attacher*/, NULL, 0);
        if (!sch) msleep(5);
    }
    if (!sch) { fprintf(stderr, "[FAIL] parent shm attach channel\n"); sdestroy(st); int ws; waitpid(pid,&ws,0); return 1; }

    fss_endpoint_t ep = {0};
    if (st->attach(st->self, sch, &ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] parent bind\n");
        sdestroy(st); int ws; waitpid(pid,&ws,0); return 1;
    }

    int pass = 0;
    for (int attempt = 0; attempt < 20 && !pass; attempt++) {
        uint8_t wregion[TLM_REGION], wpay[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
        fss_carrier_t wc;
        build_txn(wregion, wpay, CMD_WRITE, 0, 4, &wc);
        int wrc = ep.send(ep.send_ctx, &wc);

        uint8_t rregion[TLM_REGION], rpay[4] = { 0, 0, 0, 0 };
        fss_carrier_t rc;
        build_txn(rregion, rpay, CMD_READ, 0, 4, &rc);
        int rrc = ep.send(ep.send_ctx, &rc);

        int32_t wst = 0, rst = 0;
        memcpy(&wst, wregion + OFF_STATUS, 4);
        memcpy(&rst, rregion + OFF_STATUS, 4);

        if (wrc >= 0 && rrc >= 0 && wst == TLM_OK && rst == TLM_OK &&
            memcmp(rpay, wpay, 4) == 0) {
            pass = 1;
            break;
        }
        if (attempt == 19) {
            fprintf(stderr, "[FAIL] tlm-over-shm: wrc=%d rrc=%d wst=%d rst=%d "
                    "read=%02x%02x%02x%02x (want deadbeef)\n",
                    wrc, rrc, wst, rst, rpay[0], rpay[1], rpay[2], rpay[3]);
        }
        msleep(60);
    }

    int ws = 0; waitpid(pid, &ws, 0);
    sdestroy(st);
    dlclose(sdl);

    if (pass) {
        printf("[OK] tlm-over-shm: b_transport write+read round-tripped over SHM "
               "with bus::Data inlined\n");
        return 0;
    }
    return 1;
}
