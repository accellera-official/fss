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

/* ─── the born-with (back-channel) transport: shm for an on-host agent ────────
 * The agent is spawned with ONE transport to talk back to the orchestrator.  For
 * a forked on-host agent that transport is shm; the launcher would pick zenoh for
 * a remote agent, or direct in-proc for a co-hosted one.  Choosing the transport
 * IS choosing the launch mode. */
typedef void (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);
typedef struct { void *dl; create_fn_t create; destroy_fn_t destroy; set_sink_fn_t set_sink; } shm_lib;

static int load_shm(const char *plugin, shm_lib *lib)
{
    memset(lib, 0, sizeof(*lib));
    lib->dl = dlopen(plugin, RTLD_NOW | RTLD_LOCAL);
    if (!lib->dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", plugin, dlerror()); return 1; }
    lib->create   = (create_fn_t) dlsym(lib->dl, "fss_transport_create");
    lib->destroy  = (destroy_fn_t)dlsym(lib->dl, "fss_transport_destroy");
    lib->set_sink = (set_sink_fn_t)dlsym(lib->dl, "fss_shm_set_sink");
    if (!lib->create || !lib->destroy || !lib->set_sink) {
        fprintf(stderr, "[FAIL] dlsym shm: %s\n", dlerror()); return 1;
    }
    return 0;
}
static fss_transport_t *shm_create_retry(shm_lib *lib, const char *cfg)
{
    fss_transport_t *t = NULL;
    for (int i = 0; i < 400 && !t; i++) { t = lib->create(cfg); if (!t) msleep(5); }
    return t;
}

/* ─── the control path: the "language" the orchestrator drives the agent with ──
 * NOT a standardised FSS carrier — the message form is the topology transport's
 * private business (per the paper).  Here it is a fixed opcode struct ridden in a
 * carrier's data region over a round-trip shm channel; the agent writes `status`
 * back in place and the round-trip returns it.  Capped at 256 B (the shm slot):
 * a long dll path must fit arg1 today (FLAGGED — real deployments need a larger
 * control MTU or fragmentation). */
#define CTRL_CARRIER_ID 0xC0FFEE01u
enum { OP_PING = 0, OP_CONSTRUCT = 1, OP_DONE = 9 };
typedef struct {
    uint32_t op;
    uint32_t status;     /* written back by the agent: 0 = ok */
    char     arg0[120];  /* CONSTRUCT: node name */
    char     arg1[128];  /* CONSTRUCT: dll path */
} ctrl_instr;            /* 8 + 120 + 128 = 256 == SLOT_DATA_CAP */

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

/* ─── the generic agent: connect back, take instructions, execute ────────────
 * fss_agent_run is THE uniform entry point.  It is born with only its
 * construction transport (inproc — construct-here is intrinsic to being an agent)
 * and its back-channel (shm here) + a home locator.  It holds NO topology map: it
 * creates its control endpoint, then executes whatever instructions arrive over
 * the back-channel.  The instruction interpreter runs on the shm reader thread and
 * mutates agent_state; the main thread waits for OP_DONE. */
typedef struct {
    fss_transport_t *inproc;             /* construction transport (construct-here) */
    reg_entry        reg[MAX_NODES];
    int              nreg;
    volatile int     done;
} agent_state;

static int ctrl_interpret(void *self, fss_carrier_t *c)
{
    agent_state *A = (agent_state *)self;
    if (!c || !c->data_ptr || c->data_size < sizeof(ctrl_instr)) return FSS_SEND_NO_RECEIVER;
    ctrl_instr *in = (ctrl_instr *)c->data_ptr;
    switch (in->op) {
    case OP_PING:
        in->status = 0;
        break;
    case OP_CONSTRUCT: {
        char open[600];
        snprintf(open, sizeof(open), "%s=%s", in->arg0, in->arg1);
        fss_node_t *n = A->inproc->open(A->inproc->self, open);
        if (!n || A->nreg >= MAX_NODES) { in->status = 1; break; }
        A->reg[A->nreg].name = strdup(in->arg0);
        A->reg[A->nreg].node = n;
        A->nreg++;
        in->status = 0;
        break;
    }
    case OP_DONE:
        A->done = 1;
        in->status = 0;
        break;
    default:
        in->status = 255u;
    }
    return FSS_SEND_OK;   /* round-trip: shm ships `in` (with status) back */
}

static int fss_agent_run(const char *inproc_plugin, const char *shm_plugin,
                         const char *home_locator)
{
    agent_state A;
    memset(&A, 0, sizeof(A));

    inproc_lib ilib;
    if (load_inproc(inproc_plugin, &ilib)) return 1;
    A.inproc = ilib.create(NULL);
    if (!A.inproc) { fprintf(stderr, "[FAIL] agent: inproc create\n"); return 1; }

    /* the back-channel: create the control endpoint as a round-trip shm server so
     * the orchestrator (the requester) can drive it and read status back. */
    shm_lib shm;
    if (load_shm(shm_plugin, &shm)) return 1;
    char cfg[256];
    snprintf(cfg, sizeof(cfg), "create-rr:%s", home_locator);
    fss_transport_t *ctl = shm_create_retry(&shm, cfg);
    if (!ctl) { fprintf(stderr, "[FAIL] agent: control create(%s)\n", cfg); return 1; }
    fss_endpoint_t control; memset(&control, 0, sizeof(control));
    control.self = &A; control.receive = ctrl_interpret;
    shm.set_sink(ctl, &control);

    /* take instructions until told we are done (bounded). */
    for (int w = 0; w < 30000 && !A.done; w += 5) msleep(5);

    for (int i = 0; i < A.nreg; i++) A.inproc->close(A.inproc->self, A.reg[i].node);
    shm.destroy(ctl);
    ilib.destroy(A.inproc);
    if (!A.done) { fprintf(stderr, "[FAIL] agent: no DONE within timeout\n"); return 1; }
    fprintf(stderr, "[agent] ok: constructed %d node(s)\n", A.nreg);
    return 0;
}

/* Drive one forked agent over the control channel: CONSTRUCT then DONE.  Returns
 * 0 if both round-trips succeed and the agent exits cleanly.  This is the bounded
 * proof of the control path (no data/time/sim wiring yet). */
static int drive_agent_construct(const char *shm_plugin, const char *ctl_name,
                                 const char *node, const char *dll)
{
    shm_lib shm;
    if (load_shm(shm_plugin, &shm)) return 1;
    char cfg[256];
    snprintf(cfg, sizeof(cfg), "attach-rr:%s", ctl_name);
    fss_transport_t *ctl = shm_create_retry(&shm, cfg);  /* retries until agent creates */
    if (!ctl) { fprintf(stderr, "[FAIL] orch: control attach(%s)\n", ctl_name); return 1; }
    fss_endpoint_t cep; memset(&cep, 0, sizeof(cep));
    if (ctl->bind(ctl->self, &cep, ctl_name) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] orch: control bind\n"); shm.destroy(ctl); return 1;
    }

    ctrl_instr in; memset(&in, 0, sizeof(in));
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = CTRL_CARRIER_ID; c.data_ptr = &in; c.data_size = sizeof(in);

    in.op = OP_CONSTRUCT;
    snprintf(in.arg0, sizeof(in.arg0), "%s", node);
    snprintf(in.arg1, sizeof(in.arg1), "%s", dll);
    int rc = cep.send(cep.send_ctx, &c);
    if (rc != FSS_SEND_OK || in.status != 0) {
        fprintf(stderr, "[FAIL] orch: CONSTRUCT rc=%d status=%u\n", rc, in.status);
        shm.destroy(ctl); return 1;
    }

    memset(&in, 0, sizeof(in)); in.op = OP_DONE;
    c.data_ptr = &in; c.data_size = sizeof(in);
    rc = cep.send(cep.send_ctx, &c);
    shm.destroy(ctl);
    if (rc != FSS_SEND_OK) { fprintf(stderr, "[FAIL] orch: DONE rc=%d\n", rc); return 1; }
    return 0;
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

    /* BOUNDED CONTROL-PATH PROOF: hop1=inproc, hop2=shm.  Fork a device agent and
     * drive it over the shm control channel (CONSTRUCT + DONE).  Proves the whole
     * bootstrap seam; full data/time/sim wiring over the control path is next. */
    if (hop1_kind == K_INPROC && hop2_kind == K_SHM) {
        char ctl_name[64];
        snprintf(ctl_name, sizeof(ctl_name), "actl_%ld", (long)getpid());
        pid_t pid = fork();
        if (pid < 0) { perror("fork agent"); return 1; }
        if (pid == 0) {
            /* the forked on-host agent: born with inproc (construction) + shm
             * (back-channel) + the home locator.  Nothing else. */
            _exit(fss_agent_run(hop1_plugin, hop2_plugin, ctl_name));
        }
        int rc = drive_agent_construct(hop2_plugin, ctl_name, "dev", device);
        int ws = 0;
        waitpid(pid, &ws, 0);
        int agent_ok = WIFEXITED(ws) && WEXITSTATUS(ws) == 0;
        if (rc == 0 && agent_ok) {
            printf("AGENT CONTROL OK: forked device agent, CONSTRUCT+DONE over shm\n");
            return 0;
        }
        fprintf(stderr, "[FAIL] control-path proof: drive_rc=%d agent_ok=%d\n", rc, agent_ok);
        return 1;
    }

    /* Other cross-process topologies: not yet built. */
    if (hop1_kind != K_INPROC || hop2_kind != K_INPROC) {
        fprintf(stderr, "[SKIP] agent_host: only all-inproc + (inproc,shm) proof "
                        "implemented so far (hop1=%d hop2=%d)\n", hop1_kind, hop2_kind);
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
