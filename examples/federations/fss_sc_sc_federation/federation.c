/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * federation.c — SystemC ↔ SystemC federation host (pure C).
 *
 * Two independent SystemC artefacts, each a separate dlopen'd module with its
 * own statically-embedded SystemC kernel (RTLD_LOCAL), wired together over the
 * in-proc transport plugin:
 *
 *   ini  = fss_initiator_systemc   — drives b_transport (writes 0xDEADBEEF, reads back)
 *   mem  = fss_spi_memory_systemc  — a 4 KiB TLM RAM target
 *
 *   argv[1] = transport module   (fss_inproc .so/.dylib)
 *   argv[2] = spi_memory module  (fss_spi_memory_systemc .dylib)   — the target
 *   argv[3] = initiator module   (fss_initiator_systemc  .dylib)   — the initiator
 *
 * Flow (mirrors fss_inproc_multinode for the open/bind/send_to mechanics and
 * fss_load_probe for the sim lifecycle):
 *
 *   open mem, open ini           — both constructed; each parks in its bind
 *                                  window (kernel not yet elaborated).
 *   get_endpoint(ini, "socket")  — discovers ini's initiator socket and binds
 *                                  it to the wrapper's outbound bridge.
 *   bind(ini_ep, "mem/socket")   — installs ini_ep->send = mem's target
 *                                  endpoint receive (the identity in-proc bind).
 *   send_to mem Started          — elaborate + run the TARGET first: it must be
 *                                  live before the initiator drives, else the
 *                                  initiator's first b_transport blocks forever.
 *   send_to ini Started          — elaborate + run the initiator: its SC_THREAD
 *                                  drives the two transactions across to mem and
 *                                  prints "FEDERATION PASS" (the test oracle).
 *   settle                       — give the initiator's kernel thread time to
 *                                  complete its round-trip and print.
 *   send_to {ini,mem} Stopped    — stop both kernels (idempotent with destroy).
 *   close, destroy, dlclose      — teardown.
 *
 * The oracle is the initiator DLL's printed "FEDERATION PASS"; this host only
 * orchestrates and reports transport-level failures.
 */
#include "fss/transport_abi.h"
#include "fss/core_protocols/sim.h"   /* generated: FSS_SIM_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>   /* usleep */

/* sim::EventCode values (from atoms/sim/EventCode.libsonnet; the EventCode
 * field is at byte_offset 0, size 4 — see core_protocols/sim-events). */
#define SIM_EVENTCODE_STARTED 2u
#define SIM_EVENTCODE_STOPPED 5u

/* Deliver a one-shot sim::event{code} to a "<node>/fss/sim" control port. */
static int send_sim_event(fss_transport_t *t, const char *locator, uint32_t code)
{
    uint8_t buf[4] = { 0 };
    memcpy(buf, &code, sizeof(code));
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id        = FSS_SIM_ID;
    c.data_ptr  = buf;
    c.data_size = sizeof(buf);
    c.meta_ptr  = (void *)FSS_SIM_META; c.meta_size = FSS_SIM_META_LEN;
    return t->send_to(t->self, locator, &c);
}

int main(int argc, char *argv[])
{
    /* All resources declared + nulled up front so the single cleanup path
     * (cleanup:) never crosses an initialization. */
    void           *transport_dl = NULL;
    fss_transport_t *t            = NULL;
    fss_node_t     *mem           = NULL;
    fss_node_t     *ini           = NULL;
    fss_endpoint_t *ini_ep        = NULL;
    int             rc            = 1;   /* pessimistic until teardown succeeds */

    typedef fss_transport_t *(*create_fn_t)(const char *);
    typedef void             (*destroy_fn_t)(fss_transport_t *);
    create_fn_t  create_fn  = NULL;
    destroy_fn_t destroy_fn = NULL;

    if (argc != 4) {
        fprintf(stderr,
                "usage: %s <transport-module> <spi-memory-module> <initiator-module>\n",
                argv[0]);
        return 2;
    }

    /* Load the transport plugin and resolve its factory symbols. */
    transport_dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!transport_dl) {
        fprintf(stderr, "[FAIL] dlopen transport %s: %s\n", argv[1], dlerror());
        return 1;
    }
    create_fn  = (create_fn_t) dlsym(transport_dl, "fss_transport_create");
    destroy_fn = (destroy_fn_t)dlsym(transport_dl, "fss_transport_destroy");
    if (!create_fn || !destroy_fn) {
        fprintf(stderr, "[FAIL] dlsym transport factory: %s\n", dlerror());
        dlclose(transport_dl);
        return 1;
    }

    t = create_fn(NULL);
    if (!t) {
        fprintf(stderr, "[FAIL] fss_transport_create returned NULL\n");
        dlclose(transport_dl);
        return 1;
    }

    /* Open the target first, then the initiator (open order is independent of
     * start order; both just construct + park in the bind window). */
    {
        char open_mem[1024], open_ini[1024];
        snprintf(open_mem, sizeof(open_mem), "mem=%s", argv[2]);
        snprintf(open_ini, sizeof(open_ini), "ini=%s", argv[3]);
        mem = t->open(t->self, open_mem);
        if (!mem) { fprintf(stderr, "[FAIL] open mem\n"); goto cleanup; }
        ini = t->open(t->self, open_ini);
        if (!ini) { fprintf(stderr, "[FAIL] open ini\n"); goto cleanup; }
    }

    /* Resolve the initiator's outbound endpoint and bind it to mem's target.
     * get_endpoint binds the model's initiator port to the wrapper's bridge;
     * bind installs ini_ep->send = mem's "socket" receive. */
    ini_ep = t->get_endpoint(t->self, ini, "socket");
    if (!ini_ep) { fprintf(stderr, "[FAIL] get_endpoint(ini, socket)\n"); goto cleanup; }
    if (t->bind(t->self, ini_ep, "mem/socket") != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] bind(ini/socket -> mem/socket)\n");
        goto cleanup;
    }

    /* Start the TARGET first: it must be elaborated and running before the
     * initiator drives its first transaction (else that b_transport, dispatched
     * cross-kernel into mem, would have no running kernel to service it). */
    if (send_sim_event(t, "mem/fss/sim", SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] send_to(mem/fss/sim, Started)\n");
        goto cleanup;
    }
    /* Then start the INITIATOR: its SC_THREAD runs the write/read round-trip
     * across the federation and prints the verdict.  send_to returns once ini
     * is elaborated; its run() executes concurrently on ini's kernel thread. */
    if (send_sim_event(t, "ini/fss/sim", SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] send_to(ini/fss/sim, Started)\n");
        goto cleanup;
    }

    /* Let the initiator's kernel thread complete the round-trip and print. */
    usleep(300 * 1000);

    /* Stop both kernels (idempotent with the stop signalled at destroy). */
    send_sim_event(t, "ini/fss/sim", SIM_EVENTCODE_STOPPED);
    send_sim_event(t, "mem/fss/sim", SIM_EVENTCODE_STOPPED);

    printf("[OK] federation: ini(socket) bound to mem(socket); both lifecycles driven\n");
    rc = 0;

cleanup:
    if (ini) t->close(t->self, ini);
    if (mem) t->close(t->self, mem);
    if (t)   destroy_fn(t);
    if (transport_dl) dlclose(transport_dl);
    return rc;
}
