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
#include "fss/core_protocols/sim.h"        /* FSS_SIM_ID/META, FSS_SIM_ROUND_TRIP */
#include "fss/core_protocols/config.h"     /* FSS_CONFIG_ROUND_TRIP */
#include "fss/core_protocols/time_sync.h"  /* FSS_TIME_ROUND_TRIP */
#include "fss/known_carriers/tlm_id.h"     /* FSS_TLM_ROUND_TRIP (hop1 data) */
#include "fss/known_carriers/can_id.h"     /* FSS_CAN_ROUND_TRIP (hop2 data) */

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

/* Load a cross-process CHANNEL transport (shm or zenoh).  Both expose the factory
 * symbols + a set_sink; only the set_sink name differs, so try both (as the
 * reference's load_transport does). */
static int load_channel(const char *plugin, shm_lib *lib)
{
    memset(lib, 0, sizeof(*lib));
    lib->dl = dlopen(plugin, RTLD_NOW | RTLD_LOCAL);
    if (!lib->dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", plugin, dlerror()); return 1; }
    lib->create   = (create_fn_t) dlsym(lib->dl, "fss_transport_create");
    lib->destroy  = (destroy_fn_t)dlsym(lib->dl, "fss_transport_destroy");
    lib->set_sink = (set_sink_fn_t)dlsym(lib->dl, "fss_shm_set_sink");
    if (!lib->set_sink) lib->set_sink = (set_sink_fn_t)dlsym(lib->dl, "fss_zenoh_set_sink");
    if (!lib->create || !lib->destroy || !lib->set_sink) {
        fprintf(stderr, "[FAIL] dlsym channel: %s\n", dlerror()); return 1;
    }
    return 0;
}
static fss_transport_t *shm_create_retry(shm_lib *lib, const char *cfg)
{
    fss_transport_t *t = NULL;
    for (int i = 0; i < 400 && !t; i++) { t = lib->create(cfg); if (!t) msleep(5); }
    return t;
}

/* ─── kind-aware channel wiring (shm OR zenoh) ────────────────────────────────
 * A channel is either shm (a named local segment: create/attach + "name/ep"
 * locator) or zenoh (a keyed view on the process's shared session: a config
 * carrying the key, the pubsub/round-trip shape, and the process rendezvous role
 * + endpoint; the bind locator is the bare key).  For zenoh the SERVER and CLIENT
 * configs are identical (both are keyed views); shm distinguishes create/attach. */
static void chan_server_cfg(int zenoh, int rt, const char *name,
                            const char *role, const char *zrv, char *out, size_t n)
{
    if (!zenoh) snprintf(out, n, "%s:%s", rt ? "create-rr" : "create", name);
    else        snprintf(out, n, "key=%s;%s%s=%s", name, rt ? "" : "pubsub;", role, zrv);
}
static void chan_client_cfg(int zenoh, int rt, const char *name,
                            const char *role, const char *zrv, char *out, size_t n)
{
    if (!zenoh) snprintf(out, n, "%s:%s", rt ? "attach-rr" : "attach", name);
    else        snprintf(out, n, "key=%s;%s%s=%s", name, rt ? "" : "pubsub;", role, zrv);
}
static void chan_bind_loc(int zenoh, const char *name, const char *ep, char *out, size_t n)
{
    if (!zenoh) snprintf(out, n, "%s/%s", name, ep);
    else        snprintf(out, n, "%s", name);
}

/* ─── the control path: the "language" the orchestrator drives the agent with ──
 * NOT a standardised FSS carrier — the message form is the topology transport's
 * private business (per the paper).  Here it is a fixed opcode struct ridden in a
 * carrier's data region over a round-trip shm channel; the agent writes `status`
 * back in place and the round-trip returns it.  Capped at 256 B (the shm slot):
 * a long dll path must fit arg1 today (FLAGGED — real deployments need a larger
 * control MTU or fragmentation). */
#define CTRL_CARRIER_ID 0xC0FFEE01u
enum {
    OP_PING      = 0,
    OP_CONSTRUCT = 1,   /* arg0=node name, arg1=dll path */
    OP_SERVER    = 2,   /* inbound channel: create[-rr] arg1, set_sink -> arg0 (node/ep) */
    OP_CLIENT    = 3,   /* outbound channel: attach[-rr] arg1, bind arg0 (node/ep) -> arg1/arg2 */
    OP_ARM       = 4,   /* local_sim(arg0 node/ep, SIM_BOUND) */
    OP_BIND      = 5,   /* in-process edge INSIDE the agent: arg0 (node/ep) .send -> arg1 (node/ep) */
    OP_STOP      = 6,   /* a non-counting agent's teardown trigger (orchestrator-driven) */
    OP_DONE      = 9,   /* wiring complete: the agent arms, runs, waits, tears down */
};
enum {
    FLAG_COUNT    = 1u,   /* OP_SERVER/OP_BIND: wrap the sink with the frame-count oracle */
    FLAG_OPTIONAL = 2u,   /* OP_CLIENT: skip (status ok) if the local endpoint is absent */
    FLAG_ZENOH    = 4u,   /* OP_SERVER/OP_CLIENT: this channel rides zenoh, not shm */
};
typedef struct {
    uint32_t op;
    uint32_t status;      /* written back by the agent: 0 = ok */
    uint32_t roundtrip;   /* SERVER/CLIENT: create-rr/attach-rr vs create/attach */
    uint32_t flags;       /* FLAG_COUNT etc. */
    char     arg0[64];    /* node name, or node/ep */
    char     arg1[128];   /* dll path, or shm channel name */
    char     arg2[48];    /* CLIENT: peer endpoint name (the bind locator's ep) */
} ctrl_instr;             /* 16 + 64 + 128 + 48 = 256 == SLOT_DATA_CAP */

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
#define MAX_CH 8
typedef struct {
    fss_transport_t *inproc;              /* construction transport (construct-here) */
    shm_lib          shm;                 /* channel transport (born-with back-channel medium; also shm data) */
    shm_lib          zen; int have_zen;    /* the zenoh channel transport, loaded only for zenoh hops */
    int              zen_settled;          /* one-shot 1s settle before the first zenoh client bind */
    const char      *zrole, *zrv;          /* this process's zenoh rendezvous role + endpoint */
    reg_entry        reg[MAX_NODES]; int nreg;
    fss_transport_t *inbound[MAX_CH];  char in_zen[MAX_CH];  int n_inbound;   /* servers: destroy BEFORE close(node) */
    fss_transport_t *outbound[MAX_CH]; char out_zen[MAX_CH]; int n_outbound;  /* clients: destroy AFTER close(node) */
    counting_ctx     cs;                  /* the frame-count oracle (one data sink) */
    fss_endpoint_t   count_sink;          /* persistent sink endpoint wrapping the data ep */
    volatile int     count;
    volatile int     counting;            /* set once a FLAG_COUNT sink is installed: this agent hosts dev */
    volatile int     done;
    volatile int     stop;                /* OP_STOP arrived (non-counting agent teardown trigger) */
    char             cfg_json[64];        /* run config; each process configures its own nodes LOCALLY */
} agent_state;

/* Resolve "node/ep" against the agent's registry (node names have no '/'; the ep
 * name may, e.g. "fss/time"). */
static fss_endpoint_t *agent_resolve(agent_state *A, const char *node_ep)
{
    char buf[64]; snprintf(buf, sizeof(buf), "%s", node_ep);
    char *slash = strchr(buf, '/');
    if (!slash) return NULL;
    *slash = '\0';
    fss_node_t *n = reg_find(A->reg, A->nreg, buf);
    if (!n) return NULL;
    return A->inproc->get_endpoint(A->inproc->self, n, slash + 1);
}

/* The instruction interpreter (runs on the shm control reader thread).  Each op
 * mutates agent_state; the main thread proceeds on OP_DONE. */
static int ctrl_interpret(void *self, fss_carrier_t *c)
{
    agent_state *A = (agent_state *)self;
    if (!c || !c->data_ptr || c->data_size < sizeof(ctrl_instr)) return FSS_SEND_NO_RECEIVER;
    ctrl_instr *in = (ctrl_instr *)c->data_ptr;
    in->status = 0;
    switch (in->op) {
    case OP_PING:
        break;
    case OP_CONSTRUCT: {
        char open[600];
        snprintf(open, sizeof(open), "%s=%s", in->arg0, in->arg1);
        fss_node_t *n = A->inproc->open(A->inproc->self, open);
        if (!n || A->nreg >= MAX_NODES) { in->status = 1; break; }
        A->reg[A->nreg].name = strdup(in->arg0);
        A->reg[A->nreg].node = n; A->nreg++;
        break;
    }
    case OP_SERVER: {   /* inbound channel: create[-rr] arg1, set_sink -> arg0 */
        int zenoh = (in->flags & FLAG_ZENOH) != 0;
        shm_lib *lib = zenoh ? &A->zen : &A->shm;
        fss_endpoint_t *ep = agent_resolve(A, in->arg0);
        if (!ep || A->n_inbound >= MAX_CH) { in->status = 1; break; }
        char cfg[256];
        chan_server_cfg(zenoh, in->roundtrip, in->arg1, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = shm_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        if (in->flags & FLAG_COUNT) {   /* wrap the data sink with the frame oracle */
            A->cs.inner = ep; A->cs.count = (int *)&A->count;
            A->count_sink.self = &A->cs; A->count_sink.receive = counting_receive;
            lib->set_sink(t, &A->count_sink);
            A->counting = 1;
        } else {
            lib->set_sink(t, ep);
        }
        A->in_zen[A->n_inbound] = (char)zenoh;
        A->inbound[A->n_inbound++] = t;
        break;
    }
    case OP_CLIENT: {   /* outbound channel: attach[-rr] arg1, bind arg0 -> peer */
        int zenoh = (in->flags & FLAG_ZENOH) != 0;
        shm_lib *lib = zenoh ? &A->zen : &A->shm;
        fss_endpoint_t *ep = agent_resolve(A, in->arg0);
        if (!ep) { if (in->flags & FLAG_OPTIONAL) break;   /* absent optional ep (e.g. no config pull) */
                   in->status = 1; break; }
        if (A->n_outbound >= MAX_CH) { in->status = 1; break; }
        char cfg[256];
        chan_client_cfg(zenoh, in->roundtrip, in->arg1, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = shm_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        if (zenoh && !A->zen_settled) { msleep(1000); A->zen_settled = 1; }   /* let the session rendezvous */
        char loc[128]; chan_bind_loc(zenoh, in->arg1, in->arg2, loc, sizeof(loc));
        if (t->bind(t->self, ep, loc) != FSS_SEND_OK) { in->status = 3; break; }
        A->out_zen[A->n_outbound] = (char)zenoh;
        A->outbound[A->n_outbound++] = t;
        break;
    }
    case OP_BIND: {   /* in-process edge inside the agent: arg0/.send -> arg1/.receive */
        fss_endpoint_t *from = agent_resolve(A, in->arg0);
        fss_endpoint_t *to   = agent_resolve(A, in->arg1);
        if (!from || !to) { in->status = 1; break; }
        if (in->flags & FLAG_COUNT) {   /* tap the data edge with the frame oracle */
            A->cs.inner = to; A->cs.count = (int *)&A->count;
            from->send = counting_receive; from->send_ctx = &A->cs;
            A->counting = 1;
        } else {                        /* identity bind through the construction transport */
            if (A->inproc->bind(A->inproc->self, from, in->arg1) != FSS_SEND_OK) { in->status = 2; break; }
        }
        break;
    }
    case OP_STOP:
        A->stop = 1;
        break;
    case OP_DONE:
        A->done = 1;
        break;
    default:
        in->status = 255u;
    }
    return FSS_SEND_OK;   /* round-trip: shm ships `in` (with status) back */
}

/* The generic agent: born with a construction transport (inproc), a back-channel
 * (shm) + a home locator, and a completion bound (frames — its own wait limit,
 * per the reference; the real frame count arrives via config pull).  If any of its
 * data edges ride zenoh, it is also born with the zenoh plugin + its process
 * rendezvous role/endpoint (control always stays on shm).  Connects, takes
 * instructions, then arms + runs + waits + tears down. */
static int fss_agent_run(const char *inproc_plugin, const char *shm_plugin,
                         const char *zenoh_plugin, const char *zrole, const char *zrv,
                         const char *home_locator, int frames, int period_us)
{
    agent_state A; memset(&A, 0, sizeof(A));
    A.zrole = zrole; A.zrv = zrv;
    build_config_json(frames, period_us, A.cfg_json, sizeof(A.cfg_json));

    inproc_lib ilib;
    if (load_inproc(inproc_plugin, &ilib)) return 1;
    A.inproc = ilib.create(NULL);
    if (!A.inproc) { fprintf(stderr, "[FAIL] agent: inproc create\n"); return 1; }
    if (load_channel(shm_plugin, &A.shm)) return 1;
    if (zenoh_plugin) { if (load_channel(zenoh_plugin, &A.zen)) return 1; A.have_zen = 1; }

    char cfg[256];
    snprintf(cfg, sizeof(cfg), "create-rr:%s", home_locator);
    fss_transport_t *ctl = shm_create_retry(&A.shm, cfg);
    if (!ctl) { fprintf(stderr, "[FAIL] agent: control create(%s)\n", cfg); return 1; }
    fss_endpoint_t control; memset(&control, 0, sizeof(control));
    control.self = &A; control.receive = ctrl_interpret;
    A.shm.set_sink(ctl, &control);

    for (int w = 0; w < 30000 && !A.done; w += 5) msleep(5);
    if (!A.done) { fprintf(stderr, "[FAIL] agent: no DONE\n"); return 1; }

    /* each process configures ITS OWN nodes locally: the run JSON is identical
     * everywhere (born-with frames/period), so a node's config pull is served by a
     * local responder — no config channel crosses the process boundary (which would
     * be a leaf-to-leaf link a zenoh star cannot route).  Optional: absent on
     * rust/fmi controllers. */
    for (int i = 0; i < A.nreg; i++) {
        fss_endpoint_t *cfg = A.inproc->get_endpoint(A.inproc->self, A.reg[i].node, "fss/config");
        if (cfg) { cfg->send = config_responder; cfg->send_ctx = A.cfg_json; }
    }

    /* arm every hosted node (SIM_BOUND), sink-first (last-constructed first — the
     * orchestrator constructs the sink dev before ctrl).  A sink node runs at once
     * and reports Elaborated UP; its config pull fires here (fss/config is local). */
    for (int i = A.nreg - 1; i >= 0; i--)
        local_sim(A.inproc->get_endpoint(A.inproc->self, A.reg[i].node, "fss/sim"), SIM_BOUND);

    /* A counting agent hosts dev: it self-stops once the frames land, and its exit
     * code is the delivery oracle.  A non-counting agent (e.g. a lone ctrl in the
     * shm/shm split) has no local frame count; the orchestrator tells it when to
     * tear down (OP_STOP), after the dev-hosting agent has reported delivery. */
    int ok;
    if (A.counting) {
        ok = wait_for_count(&A.count, frames, 15000);
    } else {
        for (int w = 0; w < 30000 && !A.stop; w += 5) msleep(5);
        ok = A.stop ? 1 : 0;
    }

    for (int i = 0; i < A.nreg; i++)
        local_sim(A.inproc->get_endpoint(A.inproc->self, A.reg[i].node, "fss/sim"), SIM_STOPPED);
    msleep(200);

    /* teardown: inbound (readers sink INTO our nodes) BEFORE close; outbound (our
     * clock sends THROUGH them, close joins the clock) AFTER close; then control +
     * construction transport.  The construction transport is separate from every
     * channel, so all inbound channels must die before close frees the endpoints. */
    for (int i = 0; i < A.n_inbound; i++)  (A.in_zen[i]  ? &A.zen : &A.shm)->destroy(A.inbound[i]);
    for (int i = 0; i < A.nreg; i++)       A.inproc->close(A.inproc->self, A.reg[i].node);
    for (int i = 0; i < A.n_outbound; i++) (A.out_zen[i] ? &A.zen : &A.shm)->destroy(A.outbound[i]);
    A.shm.destroy(ctl);
    ilib.destroy(A.inproc);
    if (!ok) fprintf(stderr, "[FAIL] agent: count=%d/%d\n", A.count, frames);
    return ok ? 0 : 1;
}

/* Send one control instruction, round-trip; returns the agent's status (or -1 on
 * transport failure). */
static int ctrl_send(fss_endpoint_t *cep, uint32_t op, uint32_t rt, uint32_t flags,
                     const char *a0, const char *a1, const char *a2)
{
    ctrl_instr in; memset(&in, 0, sizeof(in));
    in.op = op; in.roundtrip = rt; in.flags = flags;
    if (a0) snprintf(in.arg0, sizeof(in.arg0), "%s", a0);
    if (a1) snprintf(in.arg1, sizeof(in.arg1), "%s", a1);
    if (a2) snprintf(in.arg2, sizeof(in.arg2), "%s", a2);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = CTRL_CARRIER_ID; c.data_ptr = &in; c.data_size = sizeof(in);
    if (cep->send(cep->send_ctx, &c) != FSS_SEND_OK) return -1;
    return (int)in.status;
}

/* Orchestrator-side channel helpers (its half of each cross edge), kind-aware.
 * `lib` is the shm or zenoh channel lib; role/zrv are used for zenoh only; the
 * client's one-shot 1s settle (via *settled) lets the shared session rendezvous
 * before the first cross-session bind. */
static fss_transport_t *orch_server(shm_lib *lib, int zenoh, int rt, const char *name,
                                    const char *role, const char *zrv, fss_endpoint_t *sink)
{
    char cfg[256]; chan_server_cfg(zenoh, rt, name, role, zrv, cfg, sizeof(cfg));
    fss_transport_t *t = shm_create_retry(lib, cfg);
    if (t) lib->set_sink(t, sink);
    return t;
}
static fss_transport_t *orch_client(shm_lib *lib, int zenoh, int rt, const char *name,
                                    const char *role, const char *zrv, int *settled,
                                    fss_endpoint_t *local, const char *ep)
{
    if (!local) return NULL;
    char cfg[256]; chan_client_cfg(zenoh, rt, name, role, zrv, cfg, sizeof(cfg));
    fss_transport_t *t = shm_create_retry(lib, cfg);
    if (!t) return NULL;
    if (zenoh && settled && !*settled) { msleep(1000); *settled = 1; }
    char loc[128]; chan_bind_loc(zenoh, name, ep, loc, sizeof(loc));
    if (t->bind(t->self, local, loc) != FSS_SEND_OK) return NULL;
    return t;
}

/* ─── launcher: inproc hop1 (init+ctrl local) + CROSS hop2 (device is an agent) ─
 * The orchestrator hosts init+ctrl on its own inproc transport, wires hop1
 * in-process, forks a device agent, and drives the device's hop2 wiring over the
 * control channel while building its own half of each hop2 edge.  hop2 is shm or
 * zenoh (h2_zen); for zenoh the orchestrator hosts ctrl = the star CENTRE, so it
 * LISTENs and the device agent CONNECTs.  Creation is interleaved so each attach
 * follows its matching create (the config client is issued LAST, the reference's
 * deadlock-avoidance order). */
static int run_launcher_inproc_shm(const char *inproc_plugin, const char *shm_plugin,
                                   const char *zenoh_plugin, int h2_zen, const char *zrv,
                                   const char *initiator, const char *controller,
                                   const char *device, int frames, int period_us)
{
    /* channel names + control locator, pid-keyed to avoid cross-run clashes.  The
     * names double as shm segment names and (single-chunk) zenoh key expressions. */
    long pid = (long)getpid();
    char d2[64], t2a[64], t2b[64], s2[64], ctl_name[64];
    snprintf(d2,  sizeof(d2),  "a%ld_d2",   pid);  snprintf(t2a, sizeof(t2a), "a%ld_t2a", pid);
    snprintf(t2b, sizeof(t2b), "a%ld_t2b",  pid);  snprintf(s2,  sizeof(s2),  "a%ld_s2",  pid);
    snprintf(ctl_name, sizeof(ctl_name), "actl_%ld", pid);
    const uint32_t zf = h2_zen ? FLAG_ZENOH : 0u;   /* hop2 channel-kind flag for the agent */
    int zset = 0;                                   /* orchestrator's one-shot zenoh settle */

    /* fork the device agent (construction inproc + shm control back-channel; zenoh
     * data + connect role when hop2 is zenoh). */
    pid_t apid = fork();
    if (apid < 0) { perror("fork agent"); return 1; }
    if (apid == 0) _exit(fss_agent_run(inproc_plugin, shm_plugin,
                                       h2_zen ? zenoh_plugin : NULL, "connect", zrv, ctl_name, frames, period_us));

    int rc = 1;
    inproc_lib ilib; shm_lib shm; shm_lib zen; int have_zen = 0;
    shm_lib *ch = &shm;                             /* the hop2 channel lib */
    fss_transport_t *t = NULL, *ctl = NULL;
    fss_transport_t *c_data = NULL, *c_t2a = NULL, *s_t2b = NULL, *s_s2 = NULL;
    fss_node_t *init = NULL, *ctrl = NULL;
    fed_status fed = { 0, 0 };
    char cfg_json[64]; build_config_json(frames, period_us, cfg_json, sizeof(cfg_json));

    if (load_inproc(inproc_plugin, &ilib) || load_channel(shm_plugin, &shm)) goto done;
    if (h2_zen) { if (load_channel(zenoh_plugin, &zen)) goto done; have_zen = 1; ch = &zen; }
    t = ilib.create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] orch: inproc create\n"); goto done; }

    { char o[600]; snprintf(o, sizeof(o), "init=%s", initiator); init = t->open(t->self, o); }
    { char o[600]; snprintf(o, sizeof(o), "ctrl=%s", controller); ctrl = t->open(t->self, o); }
    if (!init || !ctrl) { fprintf(stderr, "[FAIL] orch: open init/ctrl\n"); goto done; }

    fss_endpoint_t *init_socket = t->get_endpoint(t->self, init, "socket");
    fss_endpoint_t *init_time   = t->get_endpoint(t->self, init, "fss/time");
    fss_endpoint_t *init_sim    = t->get_endpoint(t->self, init, "fss/sim");
    fss_endpoint_t *init_simc   = t->get_endpoint(t->self, init, "fss/sim/ctrl");
    fss_endpoint_t *ctrl_tx     = t->get_endpoint(t->self, ctrl, "tx");
    fss_endpoint_t *can_tx      = t->get_endpoint(t->self, ctrl, "can_tx");
    fss_endpoint_t *ctrl_t0     = t->get_endpoint(t->self, ctrl, "fss/time");      /* init peer */
    fss_endpoint_t *ctrl_t1     = t->get_endpoint(t->self, ctrl, "fss/time/dev");  /* dev peer  */
    fss_endpoint_t *ctrl_sim    = t->get_endpoint(t->self, ctrl, "fss/sim");
    fss_endpoint_t *ctrl_simd   = t->get_endpoint(t->self, ctrl, "fss/sim/dev");   /* dev's Elaborated sink */
    if (!init_socket || !ctrl_tx || !can_tx || !ctrl_t0 || !ctrl_t1) {
        fprintf(stderr, "[FAIL] orch: endpoints\n"); goto done; }

    /* orchestrator taps: fed-status latch (source) + config responders (fan-in). */
    if (init_sim) { init_sim->send = fed_status_receive; init_sim->send_ctx = &fed; }
    { fss_endpoint_t *e;
      if ((e = t->get_endpoint(t->self, init, "fss/config"))) { e->send = config_responder; e->send_ctx = cfg_json; }
      if ((e = t->get_endpoint(t->self, ctrl, "fss/config"))) { e->send = config_responder; e->send_ctx = cfg_json; } }

    /* hop1 in-process (init <-> ctrl): data + bidirectional time + sim UP. */
    if (t->bind(t->self, init_socket, "ctrl/tx") != FSS_SEND_OK ||
        t->bind(t->self, init_time,   "ctrl/fss/time") != FSS_SEND_OK ||
        t->bind(t->self, ctrl_t0,     "init/fss/time") != FSS_SEND_OK ||
        (ctrl_sim && init_simc && t->bind(t->self, ctrl_sim, "init/fss/sim/ctrl") != FSS_SEND_OK)) {
        fprintf(stderr, "[FAIL] orch: hop1 in-process binds\n"); goto done;
    }

    /* control channel to the device agent (requester side). */
    { char c[256]; snprintf(c, sizeof(c), "attach-rr:%s", ctl_name);
      ctl = shm_create_retry(&shm, c); }
    if (!ctl) { fprintf(stderr, "[FAIL] orch: control attach\n"); goto done; }
    fss_endpoint_t cep; memset(&cep, 0, sizeof(cep));
    if (ctl->bind(ctl->self, &cep, ctl_name) != FSS_SEND_OK) { fprintf(stderr, "[FAIL] orch: control bind\n"); goto done; }

    /* drive the device + build the orchestrator's half of each hop2 edge,
     * interleaved so every attach follows its matching create. */
    if (ctrl_send(&cep, OP_CONSTRUCT, 0, 0, "dev", device, NULL) != 0) { fprintf(stderr, "[FAIL] drive: CONSTRUCT\n"); goto done; }

    /* data: device SERVER (counts) ; orch CLIENT (ctrl/can_tx -> dev/can_rx). */
    if (ctrl_send(&cep, OP_SERVER, FSS_CAN_ROUND_TRIP, zf | FLAG_COUNT, "dev/can_rx", d2, NULL) != 0) { fprintf(stderr, "[FAIL] drive: SERVER data\n"); goto done; }
    c_data = orch_client(ch, h2_zen, FSS_CAN_ROUND_TRIP, d2, "listen", zrv, &zset, can_tx, "can_rx");
    if (!c_data) { fprintf(stderr, "[FAIL] orch: data client\n"); goto done; }

    /* time ctrl->dev: device SERVER (sink dev/fss/time) ; orch CLIENT. */
    if (ctrl_send(&cep, OP_SERVER, FSS_TIME_ROUND_TRIP, zf, "dev/fss/time", t2a, NULL) != 0) { fprintf(stderr, "[FAIL] drive: SERVER time-in\n"); goto done; }
    c_t2a = orch_client(ch, h2_zen, FSS_TIME_ROUND_TRIP, t2a, "listen", zrv, &zset, ctrl_t1, "fss/time");
    if (!c_t2a) { fprintf(stderr, "[FAIL] orch: t2a client\n"); goto done; }

    /* time dev->ctrl: orch SERVER (sink ctrl/fss/time/dev) ; device CLIENT. */
    s_t2b = orch_server(ch, h2_zen, FSS_TIME_ROUND_TRIP, t2b, "listen", zrv, ctrl_t1);
    if (!s_t2b) { fprintf(stderr, "[FAIL] orch: t2b server\n"); goto done; }
    if (ctrl_send(&cep, OP_CLIENT, FSS_TIME_ROUND_TRIP, zf, "dev/fss/time", t2b, "fss/time") != 0) { fprintf(stderr, "[FAIL] drive: CLIENT time-out\n"); goto done; }

    /* sim dev->ctrl (UP): orch SERVER (sink ctrl/fss/sim/dev) ; device CLIENT. */
    if (!ctrl_simd) { fprintf(stderr, "[FAIL] orch: no ctrl/fss/sim/dev\n"); goto done; }
    s_s2 = orch_server(ch, h2_zen, FSS_SIM_ROUND_TRIP, s2, "listen", zrv, ctrl_simd);
    if (!s_s2) { fprintf(stderr, "[FAIL] orch: sim server\n"); goto done; }
    if (ctrl_send(&cep, OP_CLIENT, FSS_SIM_ROUND_TRIP, zf, "dev/fss/sim", s2, "fss/sim/dev") != 0) { fprintf(stderr, "[FAIL] drive: CLIENT sim-out\n"); goto done; }

    /* (config is LOCAL in every process — the device agent self-configures dev.) */
    if (ctrl_send(&cep, OP_DONE, 0, 0, NULL, NULL, NULL) != 0) { fprintf(stderr, "[FAIL] drive: DONE\n"); goto done; }

    /* arm the local nodes; the device armed itself on DONE.  Wait for the wave. */
    if (ctrl_sim) local_sim(ctrl_sim, SIM_BOUND);
    local_sim(init_sim, SIM_BOUND);
    if (!wait_for_flag(&fed.ready, 30000)) fprintf(stderr, "[WARN] orch: federation not ready\n");

    /* the device agent counts frames; its clean exit is the delivery oracle. */
    { int ws = 0; waitpid(apid, &ws, 0); apid = -1;
      if (WIFEXITED(ws) && WEXITSTATUS(ws) == 0) {
          printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
          printf("PLATFORM CAN PERF: frames=%d ns_per_txn=0.0 txns_per_sec=0\n", frames);
          rc = 0;
      } else fprintf(stderr, "[FAIL] device agent exit ws=%d\n", ws);
    }

    local_sim(init_sim, SIM_STOPPED);
    if (ctrl_sim) local_sim(ctrl_sim, SIM_STOPPED);

done:
    /* teardown: orch inbound servers before close; outbound clients after. */
    if (s_t2b) ch->destroy(s_t2b);
    if (s_s2)  ch->destroy(s_s2);
    if (init && t) t->close(t->self, init);
    if (ctrl && t) t->close(t->self, ctrl);
    if (c_data) ch->destroy(c_data);
    if (c_t2a)  ch->destroy(c_t2a);
    if (ctl) shm.destroy(ctl);
    if (t) ilib.destroy(t);
    (void)have_zen;
    if (apid > 0) { int ws; waitpid(apid, &ws, 0); }
    return rc;
}

/* ─── launcher: shm hop1 (init local) + inproc hop2 (ctrl+dev co-hosted agent) ──
 * The mirror of run_launcher_inproc_shm: here the SINK side is grouped.  The
 * orchestrator hosts init alone; ONE agent hosts ctrl+dev, and the ctrl<->dev
 * (hop2) edges are IN-PROCESS inside that agent (OP_BIND), including the data edge
 * whose frame oracle the agent itself carries (so the agent is the counter and its
 * exit code is the delivery verdict).  Only the init<->ctrl (hop1) edges cross the
 * process boundary over shm. */
static int run_launcher_shm_inproc(const char *inproc_plugin, const char *shm_plugin,
                                   const char *zenoh_plugin, int h1_zen, const char *zrv,
                                   const char *initiator, const char *controller,
                                   const char *device, int frames, int period_us)
{
    long pid = (long)getpid();
    char dch[64], t1a[64], t1b[64], s1[64], ctl_name[64];
    snprintf(dch, sizeof(dch),  "b%ld_d1",   pid);  snprintf(t1a, sizeof(t1a), "b%ld_t1a", pid);
    snprintf(t1b, sizeof(t1b),  "b%ld_t1b",  pid);  snprintf(s1,  sizeof(s1),  "b%ld_s1",  pid);
    snprintf(ctl_name, sizeof(ctl_name), "bctl_%ld", pid);
    const uint32_t zf = h1_zen ? FLAG_ZENOH : 0u;   /* hop1 channel-kind flag */
    int zset = 0;

    /* fork the ctrl+dev agent.  It hosts ctrl = the star CENTRE, so for zenoh it
     * LISTENs (the orchestrator's init connects). */
    pid_t apid = fork();
    if (apid < 0) { perror("fork agent"); return 1; }
    if (apid == 0) _exit(fss_agent_run(inproc_plugin, shm_plugin,
                                       h1_zen ? zenoh_plugin : NULL, "listen", zrv, ctl_name, frames, period_us));

    int rc = 1;
    inproc_lib ilib; shm_lib shm; shm_lib zen; int have_zen = 0;
    shm_lib *ch = &shm;                             /* the hop1 channel lib */
    fss_transport_t *t = NULL, *ctl = NULL;
    fss_transport_t *c_data = NULL, *c_t1a = NULL, *s_t1b = NULL, *s_s1 = NULL;
    fss_node_t *init = NULL;
    fed_status fed = { 0, 0 };
    char cfg_json[64]; build_config_json(frames, period_us, cfg_json, sizeof(cfg_json));

    if (load_inproc(inproc_plugin, &ilib) || load_channel(shm_plugin, &shm)) goto done;
    if (h1_zen) { if (load_channel(zenoh_plugin, &zen)) goto done; have_zen = 1; ch = &zen; }
    t = ilib.create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] orch: inproc create\n"); goto done; }

    { char o[600]; snprintf(o, sizeof(o), "init=%s", initiator); init = t->open(t->self, o); }
    if (!init) { fprintf(stderr, "[FAIL] orch: open init\n"); goto done; }

    fss_endpoint_t *init_socket = t->get_endpoint(t->self, init, "socket");
    fss_endpoint_t *init_time   = t->get_endpoint(t->self, init, "fss/time");
    fss_endpoint_t *init_sim    = t->get_endpoint(t->self, init, "fss/sim");
    fss_endpoint_t *init_simc   = t->get_endpoint(t->self, init, "fss/sim/ctrl");
    if (!init_socket || !init_time || !init_simc) { fprintf(stderr, "[FAIL] orch: endpoints\n"); goto done; }

    /* orchestrator taps (init is local): fed-status latch + local config for init. */
    if (init_sim) { init_sim->send = fed_status_receive; init_sim->send_ctx = &fed; }
    { fss_endpoint_t *e;
      if ((e = t->get_endpoint(t->self, init, "fss/config"))) { e->send = config_responder; e->send_ctx = cfg_json; } }

    /* control channel to the agent (requester side). */
    { char c[256]; snprintf(c, sizeof(c), "attach-rr:%s", ctl_name); ctl = shm_create_retry(&shm, c); }
    if (!ctl) { fprintf(stderr, "[FAIL] orch: control attach\n"); goto done; }
    fss_endpoint_t cep; memset(&cep, 0, sizeof(cep));
    if (ctl->bind(ctl->self, &cep, ctl_name) != FSS_SEND_OK) { fprintf(stderr, "[FAIL] orch: control bind\n"); goto done; }

    /* construct the agent's nodes (sink dev first -> armed sink-first) + wire the
     * hop2 in-process edges INSIDE the agent (OP_BIND); the data edge carries the
     * frame oracle (FLAG_COUNT), so the agent counts. */
    if (ctrl_send(&cep, OP_CONSTRUCT, 0, 0, "dev",  device,     NULL) != 0) { fprintf(stderr, "[FAIL] drive: CONSTRUCT dev\n"); goto done; }
    if (ctrl_send(&cep, OP_CONSTRUCT, 0, 0, "ctrl", controller, NULL) != 0) { fprintf(stderr, "[FAIL] drive: CONSTRUCT ctrl\n"); goto done; }
    if (ctrl_send(&cep, OP_BIND, 0, FLAG_COUNT, "ctrl/can_tx",      "dev/can_rx",         NULL) != 0) { fprintf(stderr, "[FAIL] drive: BIND data\n"); goto done; }
    if (ctrl_send(&cep, OP_BIND, 0, 0,          "ctrl/fss/time/dev","dev/fss/time",       NULL) != 0) { fprintf(stderr, "[FAIL] drive: BIND time->dev\n"); goto done; }
    if (ctrl_send(&cep, OP_BIND, 0, 0,          "dev/fss/time",     "ctrl/fss/time/dev",  NULL) != 0) { fprintf(stderr, "[FAIL] drive: BIND time->ctrl\n"); goto done; }
    if (ctrl_send(&cep, OP_BIND, 0, 0,          "dev/fss/sim",      "ctrl/fss/sim/dev",   NULL) != 0) { fprintf(stderr, "[FAIL] drive: BIND sim-up\n"); goto done; }

    /* hop1 data (init/socket -> ctrl/tx, TLM round-trip): agent SERVER ; orch CLIENT. */
    if (ctrl_send(&cep, OP_SERVER, FSS_TLM_ROUND_TRIP, zf, "ctrl/tx", dch, NULL) != 0) { fprintf(stderr, "[FAIL] drive: SERVER data\n"); goto done; }
    c_data = orch_client(ch, h1_zen, FSS_TLM_ROUND_TRIP, dch, "connect", zrv, &zset, init_socket, "tx");
    if (!c_data) { fprintf(stderr, "[FAIL] orch: data client\n"); goto done; }

    /* time init->ctrl: agent SERVER (sink ctrl/fss/time) ; orch CLIENT. */
    if (ctrl_send(&cep, OP_SERVER, FSS_TIME_ROUND_TRIP, zf, "ctrl/fss/time", t1a, NULL) != 0) { fprintf(stderr, "[FAIL] drive: SERVER time-in\n"); goto done; }
    c_t1a = orch_client(ch, h1_zen, FSS_TIME_ROUND_TRIP, t1a, "connect", zrv, &zset, init_time, "fss/time");
    if (!c_t1a) { fprintf(stderr, "[FAIL] orch: t1a client\n"); goto done; }

    /* time ctrl->init: orch SERVER (sink init/fss/time) ; agent CLIENT. */
    s_t1b = orch_server(ch, h1_zen, FSS_TIME_ROUND_TRIP, t1b, "connect", zrv, init_time);
    if (!s_t1b) { fprintf(stderr, "[FAIL] orch: t1b server\n"); goto done; }
    if (ctrl_send(&cep, OP_CLIENT, FSS_TIME_ROUND_TRIP, zf, "ctrl/fss/time", t1b, "fss/time") != 0) { fprintf(stderr, "[FAIL] drive: CLIENT time-out\n"); goto done; }

    /* sim ctrl->init (UP): orch SERVER (sink init/fss/sim/ctrl) ; agent CLIENT. */
    s_s1 = orch_server(ch, h1_zen, FSS_SIM_ROUND_TRIP, s1, "connect", zrv, init_simc);
    if (!s_s1) { fprintf(stderr, "[FAIL] orch: sim server\n"); goto done; }
    if (ctrl_send(&cep, OP_CLIENT, FSS_SIM_ROUND_TRIP, zf, "ctrl/fss/sim", s1, "fss/sim/ctrl") != 0) { fprintf(stderr, "[FAIL] drive: CLIENT sim-out\n"); goto done; }

    /* (config is LOCAL in every process — the ctrl+dev agent self-configures both.) */
    if (ctrl_send(&cep, OP_DONE, 0, 0, NULL, NULL, NULL) != 0) { fprintf(stderr, "[FAIL] drive: DONE\n"); goto done; }

    /* arm the local node (init); the agent armed ctrl+dev on DONE.  Wait for the wave. */
    local_sim(init_sim, SIM_BOUND);
    if (!wait_for_flag(&fed.ready, 30000)) fprintf(stderr, "[WARN] orch: federation not ready\n");

    /* the agent counts frames; its clean exit is the delivery oracle. */
    { int ws = 0; waitpid(apid, &ws, 0); apid = -1;
      if (WIFEXITED(ws) && WEXITSTATUS(ws) == 0) {
          printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
          printf("PLATFORM CAN PERF: frames=%d ns_per_txn=0.0 txns_per_sec=0\n", frames);
          rc = 0;
      } else fprintf(stderr, "[FAIL] agent exit ws=%d\n", ws);
    }

    local_sim(init_sim, SIM_STOPPED);

done:
    /* teardown: orch inbound servers before close(init); outbound clients after. */
    if (s_t1b)  ch->destroy(s_t1b);
    if (s_s1)   ch->destroy(s_s1);
    if (init && t) t->close(t->self, init);
    if (c_data) ch->destroy(c_data);
    if (c_t1a)  ch->destroy(c_t1a);
    if (ctl) shm.destroy(ctl);
    if (t) ilib.destroy(t);
    (void)have_zen;
    if (apid > 0) { int ws; waitpid(apid, &ws, 0); }
    return rc;
}

/* ─── launcher: CROSS hop1 + CROSS hop2 (init local, ctrl and dev in TWO agents) ─
 * The theoretically key case.  init lives in the orchestrator; ctrl and dev are
 * each their own forked agent.  The ctrl<->dev (hop2) edge is BROKERED: neither of
 * its endpoints is local to the orchestrator, so the orchestrator mints a shared
 * channel name and drives one agent to SERVE it and the other to attach as CLIENT,
 * terminating neither end itself.  This proves the topology layer can wire a link
 * it does not own.  Each hop is shm or zenoh independently; for zenoh the ctrl
 * agent is the star CENTRE (LISTEN) and init + dev are LEAVES (CONNECT).  Config is
 * LOCAL in every process (each agent self-configures its node), so the only cross
 * links are centre<->leaf — a zenoh star routes them; there is no leaf<->leaf. */
static int run_launcher_shm_shm(const char *inproc_plugin, const char *shm_plugin,
                                const char *zenoh_plugin, int h1_zen, int h2_zen, const char *zrv,
                                const char *initiator, const char *controller,
                                const char *device, int frames, int period_us)
{
    long pid = (long)getpid();
    char h1d[64], h1ta[64], h1tb[64], h1s[64], h2d[64], h2ta[64], h2tb[64], h2s[64], ctlc[64], ctld[64];
    snprintf(h1d, 64,"c%ld_h1d",pid);   snprintf(h1ta,64,"c%ld_h1ta",pid); snprintf(h1tb,64,"c%ld_h1tb",pid);
    snprintf(h1s, 64,"c%ld_h1s",pid);   snprintf(h2d, 64,"c%ld_h2d",pid);  snprintf(h2ta,64,"c%ld_h2ta",pid);
    snprintf(h2tb,64,"c%ld_h2tb",pid);  snprintf(h2s, 64,"c%ld_h2s",pid);
    snprintf(ctlc,64,"cctl_%ld",pid);   snprintf(ctld,64,"cdtl_%ld",pid);
    const uint32_t zf1 = h1_zen ? FLAG_ZENOH : 0u, zf2 = h2_zen ? FLAG_ZENOH : 0u;
    int zset = 0;

    /* fork the two agents.  ctrl agent A = star CENTRE (LISTEN, needs zenoh if
     * either of its hops is zenoh); dev agent B = leaf (CONNECT, zenoh if hop2). */
    pid_t apid = fork();
    if (apid < 0) { perror("fork ctrl agent"); return 1; }
    if (apid == 0) _exit(fss_agent_run(inproc_plugin, shm_plugin,
                                       (h1_zen || h2_zen) ? zenoh_plugin : NULL, "listen", zrv, ctlc, frames, period_us));
    pid_t bpid = fork();
    if (bpid < 0) { perror("fork dev agent"); return 1; }
    if (bpid == 0) _exit(fss_agent_run(inproc_plugin, shm_plugin,
                                       h2_zen ? zenoh_plugin : NULL, "connect", zrv, ctld, frames, period_us));

    int rc = 1;
    inproc_lib ilib; shm_lib shm; shm_lib zen; int have_zen = 0;
    shm_lib *ch1 = &shm;                             /* hop1 channel lib (orchestrator's) */
    fss_transport_t *t = NULL, *ctl_c = NULL, *ctl_d = NULL;
    fss_transport_t *c_h1d = NULL, *c_h1ta = NULL, *s_h1tb = NULL, *s_h1s = NULL;
    fss_node_t *init = NULL;
    fed_status fed = { 0, 0 };
    char cfg_json[64]; build_config_json(frames, period_us, cfg_json, sizeof(cfg_json));
    fss_endpoint_t cepc, cepd; memset(&cepc, 0, sizeof(cepc)); memset(&cepd, 0, sizeof(cepd));

    if (load_inproc(inproc_plugin, &ilib) || load_channel(shm_plugin, &shm)) goto done;
    if (h1_zen || h2_zen) { if (load_channel(zenoh_plugin, &zen)) goto done; have_zen = 1; }
    if (h1_zen) ch1 = &zen;                          /* the orchestrator only builds hop1 channels */
    t = ilib.create(NULL);
    if (!t) { fprintf(stderr, "[FAIL] orch: inproc create\n"); goto done; }

    { char o[600]; snprintf(o, sizeof(o), "init=%s", initiator); init = t->open(t->self, o); }
    if (!init) { fprintf(stderr, "[FAIL] orch: open init\n"); goto done; }
    fss_endpoint_t *init_socket = t->get_endpoint(t->self, init, "socket");
    fss_endpoint_t *init_time   = t->get_endpoint(t->self, init, "fss/time");
    fss_endpoint_t *init_sim    = t->get_endpoint(t->self, init, "fss/sim");
    fss_endpoint_t *init_simc   = t->get_endpoint(t->self, init, "fss/sim/ctrl");
    if (!init_socket || !init_time || !init_simc) { fprintf(stderr, "[FAIL] orch: endpoints\n"); goto done; }
    if (init_sim) { init_sim->send = fed_status_receive; init_sim->send_ctx = &fed; }
    { fss_endpoint_t *e;   /* init self-configures locally */
      if ((e = t->get_endpoint(t->self, init, "fss/config"))) { e->send = config_responder; e->send_ctx = cfg_json; } }

    /* attach both control channels (requester side). */
    { char c[256]; snprintf(c, sizeof(c), "attach-rr:%s", ctlc); ctl_c = shm_create_retry(&shm, c); }
    { char c[256]; snprintf(c, sizeof(c), "attach-rr:%s", ctld); ctl_d = shm_create_retry(&shm, c); }
    if (!ctl_c || !ctl_d) { fprintf(stderr, "[FAIL] orch: control attach\n"); goto done; }
    if (ctl_c->bind(ctl_c->self, &cepc, ctlc) != FSS_SEND_OK ||
        ctl_d->bind(ctl_d->self, &cepd, ctld) != FSS_SEND_OK) { fprintf(stderr, "[FAIL] orch: control bind\n"); goto done; }

    if (ctrl_send(&cepc, OP_CONSTRUCT, 0, 0, "ctrl", controller, NULL) != 0) { fprintf(stderr, "[FAIL] drive: CONSTRUCT ctrl\n"); goto done; }
    if (ctrl_send(&cepd, OP_CONSTRUCT, 0, 0, "dev",  device,     NULL) != 0) { fprintf(stderr, "[FAIL] drive: CONSTRUCT dev\n"); goto done; }

    /* hop2 BROKERED (ctrl<->dev): server side first, then the matching client.  Both
     * endpoints are agents; the orchestrator only mints the shared channel name. */
    if (ctrl_send(&cepd, OP_SERVER, FSS_CAN_ROUND_TRIP,  zf2 | FLAG_COUNT, "dev/can_rx",         h2d,  NULL) != 0) { fprintf(stderr, "[FAIL] drive: B SERVER data\n"); goto done; }
    if (ctrl_send(&cepc, OP_CLIENT, FSS_CAN_ROUND_TRIP,  zf2,              "ctrl/can_tx",        h2d,  "can_rx") != 0) { fprintf(stderr, "[FAIL] drive: A CLIENT data\n"); goto done; }
    if (ctrl_send(&cepd, OP_SERVER, FSS_TIME_ROUND_TRIP, zf2,              "dev/fss/time",       h2ta, NULL) != 0) { fprintf(stderr, "[FAIL] drive: B SERVER time-in\n"); goto done; }
    if (ctrl_send(&cepc, OP_CLIENT, FSS_TIME_ROUND_TRIP, zf2,              "ctrl/fss/time/dev",  h2ta, "fss/time") != 0) { fprintf(stderr, "[FAIL] drive: A CLIENT time-out\n"); goto done; }
    if (ctrl_send(&cepc, OP_SERVER, FSS_TIME_ROUND_TRIP, zf2,              "ctrl/fss/time/dev",  h2tb, NULL) != 0) { fprintf(stderr, "[FAIL] drive: A SERVER time-in\n"); goto done; }
    if (ctrl_send(&cepd, OP_CLIENT, FSS_TIME_ROUND_TRIP, zf2,              "dev/fss/time",       h2tb, "fss/time/dev") != 0) { fprintf(stderr, "[FAIL] drive: B CLIENT time-out\n"); goto done; }
    if (ctrl_send(&cepc, OP_SERVER, FSS_SIM_ROUND_TRIP,  zf2,              "ctrl/fss/sim/dev",   h2s,  NULL) != 0) { fprintf(stderr, "[FAIL] drive: A SERVER sim-in\n"); goto done; }
    if (ctrl_send(&cepd, OP_CLIENT, FSS_SIM_ROUND_TRIP,  zf2,              "dev/fss/sim",        h2s,  "fss/sim/dev") != 0) { fprintf(stderr, "[FAIL] drive: B CLIENT sim-out\n"); goto done; }

    /* hop1 (init<->ctrl): init is local (orch, a leaf = CONNECT), ctrl is agent A. */
    if (ctrl_send(&cepc, OP_SERVER, FSS_TLM_ROUND_TRIP,  zf1, "ctrl/tx",       h1d,  NULL) != 0) { fprintf(stderr, "[FAIL] drive: A SERVER data\n"); goto done; }
    c_h1d = orch_client(ch1, h1_zen, FSS_TLM_ROUND_TRIP, h1d, "connect", zrv, &zset, init_socket, "tx");
    if (!c_h1d) { fprintf(stderr, "[FAIL] orch: h1d client\n"); goto done; }
    if (ctrl_send(&cepc, OP_SERVER, FSS_TIME_ROUND_TRIP, zf1, "ctrl/fss/time", h1ta, NULL) != 0) { fprintf(stderr, "[FAIL] drive: A SERVER time-in\n"); goto done; }
    c_h1ta = orch_client(ch1, h1_zen, FSS_TIME_ROUND_TRIP, h1ta, "connect", zrv, &zset, init_time, "fss/time");
    if (!c_h1ta) { fprintf(stderr, "[FAIL] orch: h1ta client\n"); goto done; }
    s_h1tb = orch_server(ch1, h1_zen, FSS_TIME_ROUND_TRIP, h1tb, "connect", zrv, init_time);
    if (!s_h1tb) { fprintf(stderr, "[FAIL] orch: h1tb server\n"); goto done; }
    if (ctrl_send(&cepc, OP_CLIENT, FSS_TIME_ROUND_TRIP, zf1, "ctrl/fss/time", h1tb, "fss/time") != 0) { fprintf(stderr, "[FAIL] drive: A CLIENT time-out\n"); goto done; }
    s_h1s = orch_server(ch1, h1_zen, FSS_SIM_ROUND_TRIP, h1s, "connect", zrv, init_simc);
    if (!s_h1s) { fprintf(stderr, "[FAIL] orch: h1s server\n"); goto done; }
    if (ctrl_send(&cepc, OP_CLIENT, FSS_SIM_ROUND_TRIP, zf1, "ctrl/fss/sim", h1s, "fss/sim/ctrl") != 0) { fprintf(stderr, "[FAIL] drive: A CLIENT sim-out\n"); goto done; }

    /* (config is LOCAL in every process — each agent self-configures its node.) */

    /* DONE dev first (sink-first arming), then ctrl; arm init last. */
    if (ctrl_send(&cepd, OP_DONE, 0, 0, NULL, NULL, NULL) != 0) { fprintf(stderr, "[FAIL] drive: DONE dev\n"); goto done; }
    if (ctrl_send(&cepc, OP_DONE, 0, 0, NULL, NULL, NULL) != 0) { fprintf(stderr, "[FAIL] drive: DONE ctrl\n"); goto done; }
    local_sim(init_sim, SIM_BOUND);
    if (!wait_for_flag(&fed.ready, 30000)) fprintf(stderr, "[WARN] orch: federation not ready\n");

    /* the dev agent counts; its clean exit is the delivery oracle.  Then stop the
     * (non-counting) ctrl agent and reap it. */
    { int ws = 0; waitpid(bpid, &ws, 0); bpid = -1;
      if (WIFEXITED(ws) && WEXITSTATUS(ws) == 0) {
          printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
          printf("PLATFORM CAN PERF: frames=%d ns_per_txn=0.0 txns_per_sec=0\n", frames);
          rc = 0;
      } else fprintf(stderr, "[FAIL] dev agent exit ws=%d\n", ws);
    }
    ctrl_send(&cepc, OP_STOP, 0, 0, NULL, NULL, NULL);
    { int ws; waitpid(apid, &ws, 0); apid = -1; }
    local_sim(init_sim, SIM_STOPPED);

done:
    if (s_h1tb)  ch1->destroy(s_h1tb);
    if (s_h1s)   ch1->destroy(s_h1s);
    if (init && t) t->close(t->self, init);
    if (c_h1d)  ch1->destroy(c_h1d);
    if (c_h1ta) ch1->destroy(c_h1ta);
    if (ctl_c) shm.destroy(ctl_c);
    if (ctl_d) shm.destroy(ctl_d);
    if (t) ilib.destroy(t);
    (void)have_zen;
    if (apid > 0) { if (cepc.send) ctrl_send(&cepc, OP_STOP, 0, 0, NULL, NULL, NULL); int ws; waitpid(apid, &ws, 0); }
    if (bpid > 0) { int ws; waitpid(bpid, &ws, 0); }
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
    const char *inproc_cli = opt_value(argc, argv, "--inproc");
    int hop1_kind, hop2_kind;
    const char *hop1_plugin, *hop2_plugin;
    int frames = framess ? atoi(framess) : DEFAULT_FRAMES;
    int period_us = periodss ? atoi(periodss) : DEFAULT_PERIOD_US;

    if (!initiator || !controller || !device ||
        !parse_hop(opt_value(argc, argv, "--hop1"), &hop1_kind, &hop1_plugin) ||
        !parse_hop(opt_value(argc, argv, "--hop2"), &hop2_kind, &hop2_plugin)) {
        fprintf(stderr, "usage: %s --hop1 <kind>:<plugin> --hop2 <kind>:<plugin> "
                        "--initiator <p> --controller <p> --device <p> "
                        "[--inproc <plugin>] [--shm <plugin>] [--frames N] [--period-us U]\n", argv[0]);
        return 2;
    }
    const char *shm_cli = opt_value(argc, argv, "--shm");

    /* Two transports the agent host ALWAYS needs, INDEPENDENT of the data hops (the
     * theory made concrete): the CONSTRUCTION transport is always inproc
     * (construct-here, the placement rule), and the agent's control BACK-CHANNEL is
     * always shm (a local fork's bootstrap medium).  Take both explicitly, falling
     * back to whichever hop names them.  A zenoh-only cross (e.g. inproc/zenoh) has
     * neither on a hop, so --inproc and --shm must be given. */
    const char *ctor = inproc_cli ? inproc_cli
                     : (hop1_kind == K_INPROC) ? hop1_plugin
                     : (hop2_kind == K_INPROC) ? hop2_plugin : NULL;
    const char *ctl_shm = shm_cli ? shm_cli
                        : (hop1_kind == K_SHM) ? hop1_plugin
                        : (hop2_kind == K_SHM) ? hop2_plugin : NULL;
    const char *zen = (hop1_kind == K_ZENOH) ? hop1_plugin
                    : (hop2_kind == K_ZENOH) ? hop2_plugin : NULL;
    int h1_zen = (hop1_kind == K_ZENOH), h2_zen = (hop2_kind == K_ZENOH);
    if (!ctor) { fprintf(stderr, "[FAIL] agent_host: need --inproc <plugin> (construction)\n"); return 2; }

    /* ONE zenoh rendezvous endpoint per run, pid-keyed (the ctrl-hosting process
     * listens here, the others connect).  Unused for shm/inproc-only topologies. */
    char zrv[64]; snprintf(zrv, sizeof(zrv), "tcp/127.0.0.1:%d", 21000 + (int)((long)getpid() % 40000));

    /* Any cross-process topology needs the shm control back-channel. */
    if ((hop1_kind != K_INPROC || hop2_kind != K_INPROC) && !ctl_shm) {
        fprintf(stderr, "[FAIL] agent_host: cross-process needs --shm <plugin> (control back-channel)\n"); return 2;
    }

    /* Dispatch by PROCESS-GROUP shape (an inproc hop keeps its two nodes co-located;
     * a shm/zenoh hop splits them).  The group holding init is the orchestrator; the
     * others are agents.  Three shapes cover all nine hop combinations. */
    /* {init,ctrl}{dev}: device is one agent, hop2 crosses. */
    if (hop1_kind == K_INPROC && hop2_kind != K_INPROC)
        return run_launcher_inproc_shm(ctor, ctl_shm, zen, h2_zen, zrv,
                                       initiator, controller, device, frames, period_us);
    /* {init}{ctrl,dev}: ctrl+dev one agent, hop1 crosses. */
    if (hop1_kind != K_INPROC && hop2_kind == K_INPROC)
        return run_launcher_shm_inproc(ctor, ctl_shm, zen, h1_zen, zrv,
                                       initiator, controller, device, frames, period_us);
    /* {init}{ctrl}{dev}: two agents, both hops cross, ctrl<->dev brokered. */
    if (hop1_kind != K_INPROC && hop2_kind != K_INPROC)
        return run_launcher_shm_shm(ctor, ctl_shm, zen, h1_zen, h2_zen, zrv,
                                    initiator, controller, device, frames, period_us);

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

    return run_agent_inproc(ctor, &plan, frames, period_us);
}
