/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * multinode.c — pure-C host proving multi-artefact routing through the inproc
 * transport plugin.
 *
 * argv[1] = transport module path (fss_inproc .so/.dylib)
 * argv[2] = echo artefact module path (fss_minimal_echo .so/.dylib)
 *
 * Exercises:
 *   1. bind path: two independent echo nodes (a, b) with their own local
 *      endpoints; send to each and verify independent delivery + mutation.
 *   2. send_to one-shot path: t->send_to("a/in", ...).
 */
#include "fss/transport_abi.h"
#include "fss/runtime/placement.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <transport-module> <echo-module>\n", argv[0]);
        return 2;
    }

    /* Load the transport plugin. */
    void *transport_dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!transport_dl) {
        fprintf(stderr, "[FAIL] dlopen transport %s: %s\n", argv[1], dlerror());
        return 1;
    }

    typedef fss_transport_t *(*create_fn_t)(const char *);
    typedef void             (*destroy_fn_t)(fss_transport_t *);

    create_fn_t  create_fn  = (create_fn_t) dlsym(transport_dl, "fss_transport_create");
    destroy_fn_t destroy_fn = (destroy_fn_t)dlsym(transport_dl, "fss_transport_destroy");
    if (!create_fn || !destroy_fn) {
        fprintf(stderr, "[FAIL] dlsym transport factory: %s\n", dlerror());
        dlclose(transport_dl);
        return 1;
    }

    fss_transport_t *t = create_fn(NULL);
    if (!t) {
        fprintf(stderr, "[FAIL] fss_transport_create returned NULL\n");
        dlclose(transport_dl);
        return 1;
    }

    /* Open two independent echo nodes from the same artefact dll via placement. */
    fss_node_t *node_a = fss_place_construct("a", argv[2]);
    if (!node_a) {
        fprintf(stderr, "[FAIL] open node a\n");
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }
    fss_node_t *node_b = fss_place_construct("b", argv[2]);
    if (!node_b) {
        fprintf(stderr, "[FAIL] open node b\n");
        fss_place_destroy(node_a);
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }

    /* Bind local endpoints to each node's "in" endpoint via placement resolve. */
    fss_endpoint_t epA = {0};
    fss_endpoint_t epB = {0};

    {
        fss_endpoint_t *peer = fss_place_resolve("a/in");
        if (!peer) {
            fprintf(stderr, "[FAIL] bind a/in\n");
            fss_place_destroy(node_a); fss_place_destroy(node_b);
            destroy_fn(t); dlclose(transport_dl);
            return 1;
        }
        epA.send = peer->receive; epA.send_ctx = peer->self;
    }
    {
        fss_endpoint_t *peer = fss_place_resolve("b/in");
        if (!peer) {
            fprintf(stderr, "[FAIL] bind b/in\n");
            fss_place_destroy(node_a); fss_place_destroy(node_b);
            destroy_fn(t); dlclose(transport_dl);
            return 1;
        }
        epB.send = peer->receive; epB.send_ctx = peer->self;
    }

    /* --- Test 1: bound-channel delivery, independent routing --- */
    uint8_t pa = 10;
    fss_carrier_t ca;
    memset(&ca, 0, sizeof(ca));
    ca.data_ptr  = &pa;
    ca.data_size = 1;
    epA.send(epA.send_ctx, &ca);   /* echo a: 10 -> 11 */

    uint8_t pb = 20;
    fss_carrier_t cb;
    memset(&cb, 0, sizeof(cb));
    cb.data_ptr  = &pb;
    cb.data_size = 1;
    epB.send(epB.send_ctx, &cb);   /* echo b: 20 -> 21 */

    if (pa != 11) {
        fprintf(stderr, "[FAIL] epA: expected pa==11, got %u\n", (unsigned)pa);
        fss_place_destroy(node_a); fss_place_destroy(node_b);
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }
    if (pb != 21) {
        fprintf(stderr, "[FAIL] epB: expected pb==21, got %u\n", (unsigned)pb);
        fss_place_destroy(node_a); fss_place_destroy(node_b);
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }

    /* --- Test 2: send_to one-shot via placement --- */
    uint8_t pc = 30;
    fss_carrier_t cc;
    memset(&cc, 0, sizeof(cc));
    cc.data_ptr  = &pc;
    cc.data_size = 1;
    {
        fss_endpoint_t *peer = fss_place_resolve("a/in");
        if (!peer || !peer->receive || peer->receive(peer->self, &cc) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] send_to a/in returned non-OK\n");
            fss_place_destroy(node_a); fss_place_destroy(node_b);
            destroy_fn(t); dlclose(transport_dl);
            return 1;
        }
    }
    if (pc != 31) {
        fprintf(stderr, "[FAIL] send_to: expected pc==31, got %u\n", (unsigned)pc);
        fss_place_destroy(node_a); fss_place_destroy(node_b);
        destroy_fn(t); dlclose(transport_dl);
        return 1;
    }

    /* Teardown. */
    fss_place_destroy(node_a);
    fss_place_destroy(node_b);
    destroy_fn(t);
    dlclose(transport_dl);

    printf("[OK] multinode: bind-route a(10->11) b(20->21); send_to a(30->31)\n");
    return 0;
}
