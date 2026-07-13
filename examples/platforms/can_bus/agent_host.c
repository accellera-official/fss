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
#include "fss/runtime/orchestrator.h"      /* shared plumbing + orchestrator taps */
#include "fss/runtime/launcher.h"          /* spawn an agent + hand it born-with */
#include "fss/core_protocols/sim.h"        /* FSS_SIM_ID/META, FSS_SIM_ROUND_TRIP */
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
/* sim codes + sleep + the shared plumbing/tap names come from orchestrator.h;
 * keep terse local aliases so the launcher/agent bodies read unchanged. */
#define SIM_BOUND      FSS_SIM_BOUND
#define SIM_ELABORATED FSS_SIM_ELABORATED
#define SIM_STARTED    FSS_SIM_STARTED
#define SIM_STOPPED    FSS_SIM_STOPPED
#define msleep              fss_msleep
#define local_sim           fss_local_sim
#define build_config_json   fss_build_config_json
#define config_responder    fss_config_responder
#define counting_receive    fss_counting_receive
#define wait_for_count      fss_wait_for_count
#define wait_for_flag       fss_wait_for_flag
#define ctrl_send           fss_ctrl_send
#define orch_server         fss_orch_server
#define orch_client         fss_orch_client
#define chan_server_cfg     fss_chan_server_cfg
#define chan_client_cfg     fss_chan_client_cfg
#define chan_bind_loc       fss_chan_bind_loc
#define shm_create_retry    fss_chan_create_retry
#define load_channel        fss_load_channel
#define load_inproc         fss_load_inproc
typedef fss_counting_ctx counting_ctx;
typedef fss_fed_status   fed_status;
typedef fss_inproc_lib   inproc_lib;
typedef fss_chan_lib     shm_lib;
#define fed_status_receive  fss_fed_status_receive

enum { K_INPROC, K_SHM, K_ZENOH };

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

/* ─── the control path: the "language" the orchestrator drives the agent with ──
 * NOT a standardised FSS carrier — the message form is the topology transport's
 * private business (per the paper).  Lifted to runtime/control-protocol (see the
 * NON-NORMATIVE banner there); this file uses short local aliases for the public
 * FSS_* names so the interpreter/driver read tersely. */
#include "fss/runtime/control_protocol.h"
#define CTRL_CARRIER_ID FSS_CTRL_CARRIER_ID
enum {
    OP_PING = FSS_OP_PING, OP_CONSTRUCT = FSS_OP_CONSTRUCT, OP_SERVER = FSS_OP_SERVER,
    OP_CLIENT = FSS_OP_CLIENT, OP_ARM = FSS_OP_ARM, OP_BIND = FSS_OP_BIND,
    OP_STOP = FSS_OP_STOP, OP_DONE = FSS_OP_DONE,
};
enum { FLAG_COUNT = FSS_CFLAG_COUNT, FLAG_OPTIONAL = FSS_CFLAG_OPTIONAL, FLAG_ZENOH = FSS_CFLAG_ZENOH };
typedef fss_ctrl_instr ctrl_instr;

/* The orchestrator scaffolding (frame-count oracle, federation-status latch,
 * config responder, sim arming, control drivers) lives in runtime/orchestrator
 * (see the model-seam note there); this file reaches it via the aliases above. */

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


/* The generic agent is now a SEPARATE BINARY (runtime/agents/agent_c ->
 * fss-agent-c): agent-core + the cdylib model loader + a thin argv main.  The
 * cross-process launchers below no longer fork a static function; they
 * fss_launch_agent(agent_c, born_with), which fork+execv's that binary and
 * hands it its born-with facts over argv.  The all-inproc degenerate path
 * (run_agent_inproc) still runs in-process; it becomes an in-proc agent in a
 * later step. */

/* ctrl_send / orch_server / orch_client live in runtime/orchestrator; aliased
 * above.  The launchers below drive agents through them. */

/* ─── launcher: inproc hop1 (init+ctrl local) + CROSS hop2 (device is an agent) ─
 * The orchestrator hosts init+ctrl on its own inproc transport, wires hop1
 * in-process, forks a device agent, and drives the device's hop2 wiring over the
 * control channel while building its own half of each hop2 edge.  hop2 is shm or
 * zenoh (h2_zen); for zenoh the orchestrator hosts ctrl = the star CENTRE, so it
 * LISTENs and the device agent CONNECTs.  Creation is interleaved so each attach
 * follows its matching create (the config client is issued LAST, the reference's
 * deadlock-avoidance order). */
static int run_launcher_inproc_shm(const char *agent_c,
                                   const char *inproc_plugin, const char *shm_plugin,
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

    /* launch the device agent (construction inproc + shm control back-channel; zenoh
     * data + connect role when hop2 is zenoh).  born-with over argv; the model
     * arrives later over the control path. */
    fss_born_with bw = { inproc_plugin, shm_plugin, h2_zen ? zenoh_plugin : NULL,
                         "connect", zrv, ctl_name, frames, period_us };
    pid_t apid = fss_launch_agent(agent_c, &bw);
    if (apid < 0) return 1;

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
static int run_launcher_shm_inproc(const char *agent_c,
                                   const char *inproc_plugin, const char *shm_plugin,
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

    /* launch the ctrl+dev agent.  It hosts ctrl = the star CENTRE, so for zenoh it
     * LISTENs (the orchestrator's init connects). */
    fss_born_with bw = { inproc_plugin, shm_plugin, h1_zen ? zenoh_plugin : NULL,
                         "listen", zrv, ctl_name, frames, period_us };
    pid_t apid = fss_launch_agent(agent_c, &bw);
    if (apid < 0) return 1;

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
static int run_launcher_shm_shm(const char *agent_c,
                                const char *inproc_plugin, const char *shm_plugin,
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

    /* launch the two agents.  ctrl agent A = star CENTRE (LISTEN, needs zenoh if
     * either of its hops is zenoh); dev agent B = leaf (CONNECT, zenoh if hop2). */
    fss_born_with bwc = { inproc_plugin, shm_plugin, (h1_zen || h2_zen) ? zenoh_plugin : NULL,
                          "listen", zrv, ctlc, frames, period_us };
    pid_t apid = fss_launch_agent(agent_c, &bwc);
    if (apid < 0) return 1;
    fss_born_with bwd = { inproc_plugin, shm_plugin, h2_zen ? zenoh_plugin : NULL,
                          "connect", zrv, ctld, frames, period_us };
    pid_t bpid = fss_launch_agent(agent_c, &bwd);
    if (bpid < 0) return 1;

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
    const char *agent_c    = opt_value(argc, argv, "--agent-c");   /* the fss-agent-c binary */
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

    /* Any cross-process topology needs the shm control back-channel + a real agent
     * binary to launch (the model lives in the agent, spawned by exec). */
    if (hop1_kind != K_INPROC || hop2_kind != K_INPROC) {
        if (!ctl_shm) { fprintf(stderr, "[FAIL] agent_host: cross-process needs --shm <plugin> (control back-channel)\n"); return 2; }
        if (!agent_c) { fprintf(stderr, "[FAIL] agent_host: cross-process needs --agent-c <binary> (the agent to launch)\n"); return 2; }
    }

    /* Dispatch by PROCESS-GROUP shape (an inproc hop keeps its two nodes co-located;
     * a shm/zenoh hop splits them).  The group holding init is the orchestrator; the
     * others are agents.  Three shapes cover all nine hop combinations. */
    /* {init,ctrl}{dev}: device is one agent, hop2 crosses. */
    if (hop1_kind == K_INPROC && hop2_kind != K_INPROC)
        return run_launcher_inproc_shm(agent_c, ctor, ctl_shm, zen, h2_zen, zrv,
                                       initiator, controller, device, frames, period_us);
    /* {init}{ctrl,dev}: ctrl+dev one agent, hop1 crosses. */
    if (hop1_kind != K_INPROC && hop2_kind == K_INPROC)
        return run_launcher_shm_inproc(agent_c, ctor, ctl_shm, zen, h1_zen, zrv,
                                       initiator, controller, device, frames, period_us);
    /* {init}{ctrl}{dev}: two agents, both hops cross, ctrl<->dev brokered. */
    if (hop1_kind != K_INPROC && hop2_kind != K_INPROC)
        return run_launcher_shm_shm(agent_c, ctor, ctl_shm, zen, h1_zen, h2_zen, zrv,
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
