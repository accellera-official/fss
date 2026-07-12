/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * agent_host.c — the CAN platform, rebuilt CLOSE TO THE THEORETICAL MODEL.
 *
 * This is the Phase-5 rework of platform_host.c.  Instead of two bespoke child
 * bodies that each know the whole topology, the work is split into:
 *
 *   - a LAUNCHER (main): decides the topology and, per process, hands an AGENT a
 *     PLAN (which nodes to construct, which edges to wire).  Ring-3, not standard.
 *   - a generic AGENT (run_agent): artefact-agnostic.  It constructs its nodes on
 *     ONE local construction transport (in-proc — construct-here, the placement
 *     rule), registers their endpoints, and wires each edge from the plan.  It
 *     knows nothing of initiator/controller/device; it interprets the plan.
 *
 * KEY REALISATION (the pin that makes this clean): CONSTRUCTION IS ALWAYS THE
 * AGENT'S LOCAL IN-PROC TRANSPORT.  Every other transport (shm/zenoh) appears
 * ONLY as a per-edge CHANNEL, attached to an already-constructed endpoint via the
 * sentinel open + set_sink / bind primitives.  The old code conflated the two
 * (shm/zenoh open() both dlopen+created the artefact AND served as the channel),
 * which is the sole reason a cross-transport in-process edge had to be hand-poked
 * (dev on inproc, ctrl on shm → no single transport knew both).  Here both are
 * constructed on the one inproc transport, so binding between them is an ordinary
 * inproc bind and the poke disappears.
 *
 * STATUS: this first cut implements the ALL-INPROC topology (single process, no
 * fork, no shm/zenoh).  Cross-process hops are the next step and the place we
 * expect the model to strain (per-edge channel transports, the readiness wave
 * across processes, teardown ordering).  The reference platform_host.c stays the
 * green 256-cell oracle; this target is developed alongside it.
 *
 * CLI (drop-in with platform_host.c):
 *   --hop1 <kind>:<plugin> --hop2 <kind>:<plugin>
 *   --initiator <p> --controller <p> --device <p> [--frames N] [--period-us U]
 */
#include "fss/transport_abi.h"
#include "fss/core_protocols/sim.h"   /* FSS_SIM_ID/META — the readiness wave */
/* config/time/tlm/can id headers return when cross-process channels need their
 * round-trip constants; the all-inproc path uses only the sim carrier. */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

#define DEFAULT_FRAMES 16
#define DEFAULT_PERIOD_US 0
#define SIM_BOUND      0u
#define SIM_ELABORATED 1u
#define SIM_STARTED    2u
#define SIM_STOPPED    5u

enum { K_INPROC, K_SHM, K_ZENOH };

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);

static void msleep(long ms) { struct timespec ts = { ms/1000, (ms%1000)*1000000L }; nanosleep(&ts, NULL); }

static int kind_of(const char *k)
{
    if (!strcmp(k, "inproc")) return K_INPROC;
    if (!strcmp(k, "shm"))    return K_SHM;
    if (!strcmp(k, "zenoh"))  return K_ZENOH;
    return -1;
}
static const char *opt_value(int argc, char **argv, const char *key)
{
    for (int i = 1; i + 1 < argc; i++)
        if (strcmp(argv[i], key) == 0) return argv[i + 1];
    return NULL;
}
static int parse_hop(const char *s, int *kind, const char **plugin)
{
    if (!s) return 0;
    const char *colon = strchr(s, ':');
    if (!colon) return 0;
    static char kbuf[16];
    size_t klen = (size_t)(colon - s);
    if (klen == 0 || klen >= sizeof(kbuf)) return 0;
    memcpy(kbuf, s, klen); kbuf[klen] = '\0';
    *kind = kind_of(kbuf);
    *plugin = colon + 1;
    return *kind >= 0;
}

/* ─── the agent's construction transport (in-proc) ────────────────────────── */
typedef struct {
    void        *dl;
    create_fn_t  create;
    destroy_fn_t destroy;
} inproc_lib;

static int load_inproc(const char *plugin, inproc_lib *lib)
{
    memset(lib, 0, sizeof(*lib));
    lib->dl = dlopen(plugin, RTLD_NOW | RTLD_LOCAL);
    if (!lib->dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", plugin, dlerror()); return 1; }
    lib->create  = (create_fn_t) dlsym(lib->dl, "fss_transport_create");
    lib->destroy = (destroy_fn_t)dlsym(lib->dl, "fss_transport_destroy");
    if (!lib->create || !lib->destroy) { fprintf(stderr, "[FAIL] dlsym factory: %s\n", dlerror()); return 1; }
    return 0;
}

/* ─── orchestrator scaffolding (NOT artefact endpoints) ───────────────────────
 * The frame-count oracle, the federation-status latch, and the config responder
 * are the LAUNCHER's measurement/config taps, not part of any artefact.  In the
 * theory these belong to the orchestrator, not the agent; here the agent installs
 * them because it owns the process.  FLAGGED as a model seam to resolve. */
typedef struct { fss_endpoint_t *inner; volatile int *count; } counting_ctx;
static int counting_receive(void *self, fss_carrier_t *c)
{
    counting_ctx *cs = (counting_ctx *)self;
    int rc = (cs->inner && cs->inner->receive)
                 ? cs->inner->receive(cs->inner->self, c) : FSS_SEND_NO_RECEIVER;
    if (rc == FSS_SEND_OK) (*cs->count)++;
    return rc;
}
static int wait_for_count(volatile int *count, int target, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5) {
        if (*count >= target) return 1;
        msleep(5);
    }
    return *count >= target;
}
static void local_sim(fss_endpoint_t *sim, uint32_t code)
{
    if (!sim || !sim->receive) return;
    uint8_t b[4]; memcpy(b, &code, 4);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_SIM_ID; c.data_ptr = b; c.data_size = sizeof(b);
    c.meta_ptr = (void *)FSS_SIM_META; c.meta_size = FSS_SIM_META_LEN;
    sim->receive(sim->self, &c);
}
typedef struct { volatile int ready; volatile int done; } fed_status;
static int fed_status_receive(void *self, fss_carrier_t *c)
{
    fed_status *f = (fed_status *)self;
    if (!f || !c || c->id != FSS_SIM_ID || !c->data_ptr) return FSS_SEND_NO_RECEIVER;
    uint32_t code = 0; memcpy(&code, c->data_ptr, sizeof(code) <= c->data_size ? sizeof(code) : c->data_size);
    if      (code == SIM_ELABORATED) f->ready = 1;
    else if (code == SIM_STOPPED)    f->done  = 1;
    return FSS_SEND_OK;
}
static int wait_for_flag(volatile int *flag, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5) {
        if (*flag) return 1;
        msleep(5);
    }
    return *flag;
}
static void build_config_json(int frames, int period_us, char *out, size_t n)
{
    if (period_us > 0) snprintf(out, n, "{\"frames\":%d,\"period_us\":%d}", frames, period_us);
    else               snprintf(out, n, "{\"frames\":%d}", frames);
}
static int config_responder(void *self, fss_carrier_t *c)
{
    const char *json = (const char *)self;
    if (!c || !c->data_ptr || c->data_size < 60 || !json) return FSS_SEND_NO_RECEIVER;
    uint8_t *base = (uint8_t *)c->data_ptr;
    size_t len = strlen(json);
    if (len > 39) len = 39;
    memset(base + 16, 0, 40); memcpy(base + 16, json, len);
    uint32_t ok = 0; memcpy(base + 56, &ok, sizeof(ok));
    return FSS_SEND_OK;
}

/* ─── the PLAN (the launcher-private "language") ──────────────────────────────
 * A node to construct locally, and edges to wire.  An in-process edge is an
 * identity bind: from_node/from_ep .send = to_node/to_ep .receive, resolved by
 * the one construction transport that opened both. */
#define MAX_NODES 4
#define MAX_EDGES 16
typedef struct { const char *name, *dll; } node_spec;
typedef struct { const char *from_node, *from_ep, *to_node, *to_ep; } edge_spec;
typedef struct {
    node_spec nodes[MAX_NODES]; int n_nodes;
    edge_spec edges[MAX_EDGES]; int n_edges;
} plan_t;

/* ─── the agent's node registry (one construction transport, all local nodes) ── */
typedef struct { const char *name; fss_node_t *node; } reg_entry;

static fss_node_t *reg_find(reg_entry *reg, int n, const char *name)
{
    for (int i = 0; i < n; i++) if (!strcmp(reg[i].name, name)) return reg[i].node;
    return NULL;
}

/* Wire one in-process identity edge through the construction transport's bind.
 * peer_locator is "to_node/to_ep"; the transport resolves it in its own node map
 * (it opened every local node) and installs from_ep->send = peer->receive. */
static int wire_edge(fss_transport_t *t, fss_node_t *from, const edge_spec *e)
{
    fss_endpoint_t *local = t->get_endpoint(t->self, from, e->from_ep);
    if (!local) { fprintf(stderr, "[FAIL] agent: no %s/%s\n", e->from_node, e->from_ep); return 1; }
    char loc[128]; snprintf(loc, sizeof(loc), "%s/%s", e->to_node, e->to_ep);
    if (t->bind(t->self, local, loc) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] agent: bind %s/%s -> %s\n", e->from_node, e->from_ep, loc); return 1;
    }
    return 0;
}

/* The generic agent for the ALL-INPROC single-process case.  Constructs every
 * node on one inproc transport, wires the plan's edges, installs the launcher's
 * taps (oracle/latch/config), runs the readiness wave, measures, tears down. */
static int run_agent_inproc(const char *inproc_plugin, const plan_t *plan,
                            int frames, int period_us)
{
    inproc_lib lib;
    if (load_inproc(inproc_plugin, &lib)) return 1;
    fss_transport_t *t = lib.create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] agent: inproc create\n"); return 1; }

    /* construct-here: every local node on the one construction transport. */
    reg_entry reg[MAX_NODES]; int nreg = 0;
    for (int i = 0; i < plan->n_nodes; i++) {
        char open[600]; snprintf(open, sizeof(open), "%s=%s", plan->nodes[i].name, plan->nodes[i].dll);
        fss_node_t *node = t->open(t->self, open);
        if (!node) { fprintf(stderr, "[FAIL] agent: open %s\n", plan->nodes[i].name); return 1; }
        reg[nreg].name = plan->nodes[i].name; reg[nreg].node = node; nreg++;
    }

    /* wire every plan edge (in-process identity binds). */
    for (int i = 0; i < plan->n_edges; i++) {
        fss_node_t *from = reg_find(reg, nreg, plan->edges[i].from_node);
        if (!from || wire_edge(t, from, &plan->edges[i])) return 1;
    }

    /* launcher taps.  init/fss/sim -> fed latch; each fss/config -> responder;
     * ctrl/can_tx -> counting oracle -> dev/can_rx. */
    fss_node_t *init = reg_find(reg, nreg, "init");
    fss_node_t *ctrl = reg_find(reg, nreg, "ctrl");
    fss_node_t *dev  = reg_find(reg, nreg, "dev");
    fed_status fed = { 0, 0 };
    char cfg_json[64]; build_config_json(frames, period_us, cfg_json, sizeof(cfg_json));

    fss_endpoint_t *init_sim = t->get_endpoint(t->self, init, "fss/sim");
    if (init_sim) { init_sim->send = fed_status_receive; init_sim->send_ctx = &fed; }
    for (int i = 0; i < nreg; i++) {
        fss_endpoint_t *cfg = t->get_endpoint(t->self, reg[i].node, "fss/config");
        if (cfg) { cfg->send = config_responder; cfg->send_ctx = cfg_json; }
    }
    fss_endpoint_t *dev_can_rx = t->get_endpoint(t->self, dev,  "can_rx");
    fss_endpoint_t *can_tx     = t->get_endpoint(t->self, ctrl, "can_tx");
    volatile int count = 0;
    counting_ctx cs = { dev_can_rx, &count };
    if (can_tx) { can_tx->send = counting_receive; can_tx->send_ctx = &cs; }

    fss_endpoint_t *ctrl_sim = t->get_endpoint(t->self, ctrl, "fss/sim");
    fss_endpoint_t *dev_sim  = t->get_endpoint(t->self, dev,  "fss/sim");

    /* readiness wave: arm every node; each runs once its downstream reports UP. */
    local_sim(dev_sim,  SIM_BOUND);
    local_sim(ctrl_sim, SIM_BOUND);
    local_sim(init_sim, SIM_BOUND);

    if (!wait_for_flag(&fed.ready, 30000))
        fprintf(stderr, "[WARN] agent: federation not ready\n");

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int ok = wait_for_count(&count, frames, 10000);
    clock_gettime(CLOCK_MONOTONIC, &t1);

    int rc = 1;
    if (ok) {
        double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9 + (double)(t1.tv_nsec - t0.tv_nsec);
        printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
        printf("PLATFORM CAN PERF: frames=%d ns_per_txn=%.1f txns_per_sec=%.0f\n",
               frames, ns / frames, ns > 0 ? frames * 1e9 / ns : 0);
        rc = 0;
    } else {
        fprintf(stderr, "[FAIL] agent: delivered=%d/%d\n", count, frames);
    }

    local_sim(init_sim, SIM_STOPPED);
    local_sim(ctrl_sim, SIM_STOPPED);
    local_sim(dev_sim,  SIM_STOPPED);
    msleep(200);
    for (int i = 0; i < nreg; i++) t->close(t->self, reg[i].node);
    lib.destroy(t);
    return rc;
}

/* ─── the launcher ────────────────────────────────────────────────────────── */
int main(int argc, char *argv[])
{
    const char *initiator  = opt_value(argc, argv, "--initiator");
    const char *controller = opt_value(argc, argv, "--controller");
    const char *device     = opt_value(argc, argv, "--device");
    const char *framess    = opt_value(argc, argv, "--frames");
    const char *periodss   = opt_value(argc, argv, "--period-us");
    int hop1_kind, hop2_kind;
    const char *hop1_plugin, *hop2_plugin;
    int frames = framess ? atoi(framess) : DEFAULT_FRAMES;
    int period_us = periodss ? atoi(periodss) : DEFAULT_PERIOD_US;

    if (!initiator || !controller || !device ||
        !parse_hop(opt_value(argc, argv, "--hop1"), &hop1_kind, &hop1_plugin) ||
        !parse_hop(opt_value(argc, argv, "--hop2"), &hop2_kind, &hop2_plugin)) {
        fprintf(stderr, "usage: %s --hop1 <kind>:<plugin> --hop2 <kind>:<plugin> "
                        "--initiator <p> --controller <p> --device <p> "
                        "[--frames N] [--period-us U]\n", argv[0]);
        return 2;
    }

    /* This first cut handles the all-inproc topology only. */
    if (hop1_kind != K_INPROC || hop2_kind != K_INPROC) {
        fprintf(stderr, "[SKIP] agent_host: only all-inproc implemented so far "
                        "(hop1=%d hop2=%d)\n", hop1_kind, hop2_kind);
        return 3;
    }

    /* The launcher builds the whole-federation plan.  init -> ctrl -> dev, with
     * bidirectional fss/time per hop and upward fss/sim.  Data flows init/socket
     * -> ctrl/tx (bind); ctrl/can_tx -> dev/can_rx is a launcher tap (oracle). */
    plan_t plan;
    plan.n_nodes = 0;
    plan.nodes[plan.n_nodes++] = (node_spec){ "init", initiator };
    plan.nodes[plan.n_nodes++] = (node_spec){ "ctrl", controller };
    plan.nodes[plan.n_nodes++] = (node_spec){ "dev",  device };
    plan.n_edges = 0;
    /* data */
    plan.edges[plan.n_edges++] = (edge_spec){ "init", "socket", "ctrl", "tx" };
    /* time hop1 (both directions) */
    plan.edges[plan.n_edges++] = (edge_spec){ "init", "fss/time", "ctrl", "fss/time" };
    plan.edges[plan.n_edges++] = (edge_spec){ "ctrl", "fss/time", "init", "fss/time" };
    /* time hop2 (both directions) */
    plan.edges[plan.n_edges++] = (edge_spec){ "ctrl", "fss/time/dev", "dev", "fss/time" };
    plan.edges[plan.n_edges++] = (edge_spec){ "dev",  "fss/time", "ctrl", "fss/time/dev" };
    /* sim UP */
    plan.edges[plan.n_edges++] = (edge_spec){ "ctrl", "fss/sim", "init", "fss/sim/ctrl" };
    plan.edges[plan.n_edges++] = (edge_spec){ "dev",  "fss/sim", "ctrl", "fss/sim/dev" };

    return run_agent_inproc(hop1_plugin, &plan, frames, period_us);
}
