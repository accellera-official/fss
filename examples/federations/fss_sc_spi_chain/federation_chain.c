/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * federation_chain.c — 3-node SystemC federation over FSS in-proc:
 *
 *     initiator ──▶ controller (bridge) ──▶ memory
 *
 * Three independent SystemC artefacts, each its own dlopen'd kernel, wired into
 * a chain. The initiator writes 0xDEADBEEF and reads it back; the controller
 * decodes the address and FORWARDS the memory-region transaction to the
 * downstream memory; the response rides back up the chain. The initiator prints
 * "FEDERATION PASS" (the ctest oracle) only if the value round-trips — which it
 * can only do if all THREE hops work.
 *
 *   argv[1]  = transport module    (fss_inproc)
 *   argv[2]  = memory module       (fss_spi_memory_systemc)      — downstream target
 *   argv[3]  = controller module   (fss_spi_controller_systemc)  — the bridge
 *   argv[4]  = initiator module    (the driver)
 *   argv[5+] = optional "name=value" config for the initiator (integers)
 *
 * The controller maps its downstream memory at 0x1000 (addresses below that are
 * its own registers). So the initiator must target the memory region to reach
 * memory.  We configure it with a CONFIG CARRIER to the standard fss/config
 * port (e.g. "target_address=4096"), in the bind window so it applies before
 * elaboration.  (Targeting 0 would hit the controller's registers and exercise
 * only 2 of the 3 hops.)  A config naming a parameter the model doesn't have is
 * harmless (Status=NotFound), so the same host drives either initiator.
 *
 * Start order is DOWNSTREAM-FIRST (mem, then ctrl, then ini): each node must be
 * elaborated and running before the node upstream of it drives a transaction in.
 */
#include "fss/transport_abi.h"
#include "fss/runtime/placement.h"
#include "fss/core_protocols/sim.h"      /* FSS_SIM_ID */
#include "fss/core_protocols/config.h"   /* FSS_CONFIG_ID */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SIM_EVENTCODE_STARTED 2u
#define SIM_EVENTCODE_STOPPED 5u
#define CONFIG_OP_SET         1u

static int send_sim_event(const char *locator, uint32_t code)
{
    uint8_t buf[4] = { 0 };
    memcpy(buf, &code, sizeof(code));
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id        = FSS_SIM_ID;
    c.data_ptr  = buf;
    c.data_size = sizeof(buf);
    c.meta_ptr  = (void *)FSS_SIM_META; c.meta_size = FSS_SIM_META_LEN;
    fss_endpoint_t *ep = fss_place_resolve(locator);
    if (!ep || !ep->receive) return FSS_SEND_UNBOUND;
    return ep->receive(ep->self, &c);
}

/* Build a config::param_request{Set, name, value} and deliver it to a node's
 * fss/config port.  Layout (param_request.jsonnet): OpCode u32@0, ParamName
 * (char* local-ptr)@8, ParamValue (8-byte LE int here)@16, Status u32@56. */
static int send_config(const char *locator,
                       const char *name, uint64_t value)
{
    uint8_t buf[60];
    memset(buf, 0, sizeof(buf));
    uint32_t op = CONFIG_OP_SET;
    memcpy(buf + 0,  &op,    sizeof(op));
    memcpy(buf + 8,  &name,  sizeof(name));    /* ParamName: pointer to caller's string */
    memcpy(buf + 16, &value, sizeof(value));
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    c.id        = FSS_CONFIG_ID;
    c.data_ptr  = buf;
    c.data_size = sizeof(buf);
    c.meta_ptr  = (void *)FSS_CONFIG_META; c.meta_size = FSS_CONFIG_META_LEN;
    fss_endpoint_t *ep = fss_place_resolve(locator);
    if (!ep || !ep->receive) return FSS_SEND_UNBOUND;
    return ep->receive(ep->self, &c);
}

int main(int argc, char *argv[])
{
    void            *transport_dl = NULL;
    fss_transport_t *t            = NULL;
    fss_node_t      *mem          = NULL;
    fss_node_t      *ctrl         = NULL;
    fss_node_t      *ini          = NULL;
    fss_endpoint_t  *ctrl_out     = NULL;
    fss_endpoint_t  *ini_ep       = NULL;
    int              rc           = 1;

    typedef fss_transport_t *(*create_fn_t)(const char *);
    typedef void             (*destroy_fn_t)(fss_transport_t *);
    create_fn_t  create_fn  = NULL;
    destroy_fn_t destroy_fn = NULL;

    if (argc < 5) {
        fprintf(stderr, "usage: %s <transport> <memory> <controller> <initiator> [name=value ...]\n", argv[0]);
        return 2;
    }

    transport_dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!transport_dl) { fprintf(stderr, "[FAIL] dlopen transport: %s\n", dlerror()); return 1; }
    create_fn  = (create_fn_t) dlsym(transport_dl, "fss_transport_create");
    destroy_fn = (destroy_fn_t)dlsym(transport_dl, "fss_transport_destroy");
    if (!create_fn || !destroy_fn) {
        fprintf(stderr, "[FAIL] dlsym transport factory: %s\n", dlerror());
        dlclose(transport_dl); return 1;
    }
    t = create_fn(NULL);
    if (!t) { fprintf(stderr, "[FAIL] transport create\n"); dlclose(transport_dl); return 1; }

    {
        mem  = fss_place_construct("mem",  argv[2]);
        if (!mem)  { fprintf(stderr, "[FAIL] open mem\n");  goto cleanup; }
        ctrl = fss_place_construct("ctrl", argv[3]);
        if (!ctrl) { fprintf(stderr, "[FAIL] open ctrl\n"); goto cleanup; }
        ini  = fss_place_construct("ini",  argv[4]);
        if (!ini)  { fprintf(stderr, "[FAIL] open ini\n");  goto cleanup; }
    }

    /* Wire the chain: controller.initiator_socket -> memory;
     * initiator -> controller.target_socket. */
    ctrl_out = fss_place_endpoint(ctrl, "initiator_socket");
    if (!ctrl_out) { fprintf(stderr, "[FAIL] get_endpoint(ctrl, initiator_socket)\n"); goto cleanup; }
    {
        fss_endpoint_t *peer = fss_place_resolve("mem/socket");
        if (!peer) { fprintf(stderr, "[FAIL] bind(ctrl/initiator_socket -> mem/socket)\n"); goto cleanup; }
        ctrl_out->send = peer->receive; ctrl_out->send_ctx = peer->self;
    }
    ini_ep = fss_place_endpoint(ini, "socket");
    if (!ini_ep) { fprintf(stderr, "[FAIL] get_endpoint(ini, socket)\n"); goto cleanup; }
    {
        fss_endpoint_t *peer = fss_place_resolve("ctrl/target_socket");
        if (!peer) { fprintf(stderr, "[FAIL] bind(ini/socket -> ctrl/target_socket)\n"); goto cleanup; }
        ini_ep->send = peer->receive; ini_ep->send_ctx = peer->self;
    }

    /* Configure the initiator via its fss/config port (bind window → applied
     * before elaboration).  Each argv[5+] is "name=value" (integer). */
    for (int i = 5; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) { fprintf(stderr, "[FAIL] bad config arg '%s'\n", argv[i]); goto cleanup; }
        *eq = '\0';
        uint64_t value = (uint64_t)strtoull(eq + 1, NULL, 0);
        send_config("ini/fss/config", argv[i], value);   /* NotFound is benign */
    }

    /* Downstream-first lifecycle: memory, then controller, then initiator. */
    if (send_sim_event("mem/fss/sim",  SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] start mem\n");  goto cleanup;
    }
    if (send_sim_event("ctrl/fss/sim", SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] start ctrl\n"); goto cleanup;
    }
    if (send_sim_event("ini/fss/sim",  SIM_EVENTCODE_STARTED) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] start ini\n");  goto cleanup;
    }

    usleep(300 * 1000);   /* let the initiator complete the round-trip + print */

    send_sim_event("ini/fss/sim",  SIM_EVENTCODE_STOPPED);
    send_sim_event("ctrl/fss/sim", SIM_EVENTCODE_STOPPED);
    send_sim_event("mem/fss/sim",  SIM_EVENTCODE_STOPPED);

    printf("[OK] spi-chain: ini -> ctrl -> mem wired; lifecycles driven\n");
    rc = 0;

cleanup:
    if (ini)  fss_place_destroy(ini);
    if (ctrl) fss_place_destroy(ctrl);
    if (mem)  fss_place_destroy(mem);
    if (t)    destroy_fn(t);
    if (transport_dl) dlclose(transport_dl);
    return rc;
}
