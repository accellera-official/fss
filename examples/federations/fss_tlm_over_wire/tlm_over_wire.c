/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * tlm_over_wire.c — a real TLM b_transport crossing a process boundary over
 * zenoh, with the pointer payload (bus::Data) inlined by the generic carrier
 * serializer (fss/c/wire.h).  This is the end-to-end proof that pointer-
 * carriers federate over the wire — the half the round-trip transport enabled.
 *
 * Two processes:
 *   CHILD  = TARGET.  Loads the SystemC memory artefact via the in-proc
 *            transport, drives it to Started, resolves its TLM target endpoint
 *            ("socket"), and registers that endpoint as the zenoh QUERYABLE
 *            sink.  Each delivered carrier becomes a b_transport on the model.
 *   PARENT = INITIATOR.  Binds a zenoh request/reply channel to the child's key
 *            and sends two flat TLM WIRE carriers: a WRITE of 4 bytes, then a
 *            READ of the same address.  Asserts the read returns the written
 *            bytes with an Ok status — i.e. the write mutated the model's memory
 *            (a real b_transport ran on the far side) and the read data came
 *            back inlined.
 *
 *   argv[1] = fss_zenoh module    argv[2] = fss_inproc module
 *   argv[3] = memory artefact dylib
 *
 * The carrier is the flat TLM form (id = FSS_TLM_ID, in-process meta with
 * bus::Data as fss:local-ptr); the transport serializes bus::Data's pointed-to
 * bytes onto the wire and the receiver's deserialize repoints it into a local
 * buffer before the SystemC foreign-receive path runs b_transport.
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
/* known_carriers/tlm/transaction.jsonnet — the complete (live) layout: real
 * tlm_generic_payload offsets, core::TypeId (vptr) slot at 0.  The host fills
 * the txn fields; zenoh flattens (drops the TypeId slot) on transmit. */
enum {
    OFF_TYPEID = 0, OFF_ADDRESS = 8, OFF_COMMAND = 16, OFF_DATA = 24,
    OFF_LENGTH = 32, OFF_STATUS = 36, OFF_DMI = 40, OFF_BE = 48,
    OFF_BE_LEN = 56, OFF_STREAMING = 60, OFF_GPOPT = 64, TLM_REGION = 72,
};
enum { CMD_READ = 0, CMD_WRITE = 1 };
enum { TLM_OK = 1 };                  /* tlm::Status Ok = 1 */
#define KEY      "fss/tlm"
#define ENDPOINT "tcp/127.0.0.1:17791"

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

static void msleep(long ms) { struct timespec t = { ms/1000, (ms%1000)*1000000L }; nanosleep(&t, NULL); }

/* Build a flat TLM wire carrier into region/payload. */
static void build_txn(uint8_t *region, uint8_t *payload, uint32_t cmd,
                      uint64_t addr, uint32_t len, fss_carrier_t *c) {
    memset(region, 0, TLM_REGION);
    memcpy(region + OFF_ADDRESS, &addr, sizeof(addr));
    memcpy(region + OFF_COMMAND, &cmd,  sizeof(cmd));
    memcpy(region + OFF_LENGTH,  &len,  sizeof(len));
    uint8_t *pp = payload;
    memcpy(region + OFF_DATA, &pp, sizeof(pp));   /* bus::Data local-ptr */
    memset(c, 0, sizeof(*c));
    /* The host builds the complete (live-layout) TLM carrier — FSS_TLM_ID +
     * FSS_TLM_META, txn fields at their real offsets, the TypeId/vtable slot
     * left zero (the host has no live GP).  The zenoh transport FLATTENS it on
     * transmit (drops the non_serializable core::TypeId, re-hashes to the flat
     * id, inlines bus::Data), so the wire carries the flat form and the SystemC
     * receiver takes its foreign/meta-walk path — never mistaking these bytes
     * for a live tlm_generic_payload. */
    c->id        = FSS_TLM_ID;
    c->data_ptr  = region;
    c->data_size = TLM_REGION;
    c->meta_ptr  = (void *)FSS_TLM_META;
    c->meta_size = FSS_TLM_META_LEN;
}

/* Deliver a sim::event{Started} (code 2) to "<node>/fss/sim" to elaborate+run. */
static void start_artefact(const char *sim_locator) {
    uint8_t buf[4]; uint32_t code = 2; memcpy(buf, &code, 4);   /* sim::EventCode::Started */
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = buf; c.data_size = 4;
    c.meta_ptr = (void *)FSS_SIM_META; c.meta_size = FSS_SIM_META_LEN;
    fss_endpoint_t *ep = fss_place_resolve(sim_locator);
    if (ep && ep->receive) ep->receive(ep->self, &c);
}

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "usage: %s <fss_zenoh> <fss_inproc> <memory-dylib>\n", argv[0]);
        return 2;
    }
    const char *zmod = argv[1], *imod = argv[2], *mem = argv[3];

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }

    if (pid == 0) {
        /* ===== CHILD = TARGET ===== */
        void *zdl = dlopen(zmod, RTLD_NOW | RTLD_LOCAL);
        void *idl = dlopen(imod, RTLD_NOW | RTLD_LOCAL);
        if (!zdl || !idl) { fprintf(stderr, "[FAIL] child dlopen\n"); _exit(1); }

        create_fn_t   zcreate  = (create_fn_t)  dlsym(zdl, "fss_transport_create");
        destroy_fn_t  zdestroy = (destroy_fn_t) dlsym(zdl, "fss_transport_destroy");
        set_sink_fn_t set_sink = (set_sink_fn_t)dlsym(zdl, "fss_zenoh_set_sink");
        create_fn_t   icreate  = (create_fn_t)  dlsym(idl, "fss_transport_create");
        destroy_fn_t  idestroy = (destroy_fn_t) dlsym(idl, "fss_transport_destroy");
        if (!zcreate || !set_sink || !icreate) { fprintf(stderr, "[FAIL] child dlsym\n"); _exit(1); }

        /* Load the memory artefact via placement, get its TLM target endpoint. */
        fss_transport_t *it = icreate(NULL);
        fss_node_t *node = fss_place_construct("mem", mem);
        if (!node) { fprintf(stderr, "[FAIL] child open memory artefact\n"); _exit(1); }

        /* Resolve the target endpoint, then start the artefact (elaborate+run). */
        fss_endpoint_t *tgt = fss_place_endpoint(node, "socket");
        start_artefact("mem/fss/sim");

        if (!tgt) { fprintf(stderr, "[FAIL] child get_endpoint(socket)\n"); _exit(1); }

        /* Bridge zenoh → the artefact's target endpoint.  Round-trip channel
         * (TLM b_transport writes a response back); attach the target as sink. */
        fss_transport_t *zt = zcreate("listen=" ENDPOINT);
        if (!zt) { fprintf(stderr, "[FAIL] child zenoh create\n"); _exit(1); }
        fss_channel_t *zch = zt->channel(zt->self, KEY, 1 /*round_trip*/, 1 /*owner*/, NULL, 0);
        if (!zch) { fprintf(stderr, "[FAIL] child zenoh channel " KEY "\n"); _exit(1); }
        zt->attach(zt->self, zch, tgt, FSS_ROLE_TARGET);
        (void)set_sink;

        msleep(1500);
        zdestroy(zt);
        fss_place_destroy(node);
        if (idestroy) idestroy(it);
        _exit(0);
    }

    /* ===== PARENT = INITIATOR ===== */
    void *zdl = dlopen(zmod, RTLD_NOW | RTLD_LOCAL);
    if (!zdl) { fprintf(stderr, "[FAIL] parent dlopen\n"); return 1; }
    create_fn_t  zcreate  = (create_fn_t) dlsym(zdl, "fss_transport_create");
    destroy_fn_t zdestroy = (destroy_fn_t)dlsym(zdl, "fss_transport_destroy");

    msleep(400);
    fss_transport_t *zt = zcreate("connect=" ENDPOINT);
    if (!zt) { fprintf(stderr, "[FAIL] parent zenoh create\n"); int ws; waitpid(pid,&ws,0); return 1; }

    fss_channel_t *zch = zt->channel(zt->self, KEY, 1 /*round_trip*/, 0 /*attacher*/, NULL, 0);
    if (!zch) { fprintf(stderr, "[FAIL] parent zenoh channel " KEY "\n"); zdestroy(zt); int ws; waitpid(pid,&ws,0); return 1; }

    fss_endpoint_t ep = {0};
    if (zt->attach(zt->self, zch, &ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK || !ep.send) {
        fprintf(stderr, "[FAIL] parent bind\n");
        zdestroy(zt); int ws; waitpid(pid,&ws,0); return 1;
    }
    msleep(300);

    int pass = 0;
    for (int attempt = 0; attempt < 20 && !pass; attempt++) {
        /* WRITE 0xDEADBEEF to address 0. */
        uint8_t wregion[TLM_REGION], wpay[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
        fss_carrier_t wc;
        build_txn(wregion, wpay, CMD_WRITE, 0, 4, &wc);
        int wrc = ep.send(ep.send_ctx, &wc);

        /* READ 4 bytes back from address 0. */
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
            fprintf(stderr, "[FAIL] tlm-over-wire: wrc=%d rrc=%d wst=%d rst=%d "
                    "read=%02x%02x%02x%02x (want deadbeef)\n",
                    wrc, rrc, wst, rst, rpay[0], rpay[1], rpay[2], rpay[3]);
        }
        msleep(60);
    }

    int ws = 0; waitpid(pid, &ws, 0);
    zdestroy(zt);
    dlclose(zdl);

    if (pass) {
        printf("[OK] tlm-over-wire: b_transport write+read round-tripped over zenoh "
               "with bus::Data inlined\n");
        return 0;
    }
    return 1;
}
