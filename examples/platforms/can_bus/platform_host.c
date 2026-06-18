/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * platform_host.c — the CAN-bus platform principle (central deploy), TIME-SYNCED.
 *
 *   initiator ──hop1 data (rr)──▶ controller ──hop2 data (1-way)──▶ device
 *      ▲  fss/time  │                  ▲  fss/time/dev  │
 *      └────────────┘ (init⇄ctrl)      └───────────────┘ (ctrl⇄dev)
 *
 * One platform, a matrix of (hop1-transport, hop2-transport, role-language).  The
 * three nodes are FAITHFUL, time-synced, free-running hosted artefacts (paced
 * initiator, queued controller, paced device — NOT driven by this process):
 *   • initiator — paces N TX register-WRITEs (a tlm txn, FSS_TLM_ID) on "socket",
 *     a SOURCE timing node (one fss/time peer = the controller);
 *   • controller — DERIVES a can::frame from each TX write on "tx" and broadcasts
 *     it ONE-WAY on "can_tx"; a 2-peer RELAY (fss/time ⇄ init, fss/time/dev ⇄ dev);
 *   • device — receives the can::frame (FSS_CAN_ID, 16 inline bytes) on "can_rx",
 *     a SINK timing node that stops at N and cascades teardown upstream.
 *
 * Central deploy (transport_abi.h universal open()): the principle ALWAYS hosts
 * the initiator; it co-hosts the controller when hop1 is inproc and the device
 * when hop2 is also inproc.  A CROSS-PROCESS hop (shm/zenoh) splits the downstream
 * node into a forked child that creates its own server transport(s) and hosts its
 * artefact.
 *
 * TIME-SYNC across hops.  fss/time is a SYMMETRIC protocol: EACH node independently
 * ORIGINATES window carriers to its peer (send → ep.send) and RECEIVES the peer's
 * windows (its endpoint's receive = a transport sink).  Over inproc, bind installs
 * local->send = peer->receive, so both directions are free with two binds.  Over
 * shm/zenoh a transport instance carries ONE direction (one sink), so each
 * cross-process fss/time DIRECTION gets its OWN dedicated channel — TWO extra time
 * channels per cross hop on top of the 1 data channel.  (Proven by the Stage-0
 * cross-process spike: shm + zenoh sync, bounded skew, detach cascade crosses the
 * boundary, 16/16 delivered.)
 *
 * MEASUREMENT.  A "transaction" = one can::frame delivered end-to-end.  The
 * principle brackets the delivery window with CLOCK_MONOTONIC (start just before
 * the initiator's Started, stop when all N are delivered/children exit) and prints
 *   PLATFORM CAN PERF: frames=F ns_per_txn=N txns_per_sec=T
 * alongside the correctness oracle.  Simulation time and wall-clock are decoupled;
 * wall-clock is only the stopwatch.  ns/txn converges to the transport's data cost
 * as the data plane is made to dominate each quantum (more frames per quantum).
 *
 * CLI:  --hop1 <kind>:<plugin> --hop2 <kind>:<plugin>
 *       --initiator <p> --controller <p> --device <p> [--frames N]
 *   (kind ∈ inproc|shm|zenoh)
 */
#include "fss/transport_abi.h"
#include "fss/core_protocols/sim.h"        /* FSS_SIM_ID, FSS_SIM_ROUND_TRIP */
#include "fss/core_protocols/config.h"     /* FSS_CONFIG_ID, FSS_CONFIG_ROUND_TRIP */
#include "fss/core_protocols/time_sync.h"  /* FSS_TIME_ID, FSS_TIME_ROUND_TRIP */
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
#define DEFAULT_PERIOD_US 0   /* 0 => model keeps its own baked-in period */
#define SIM_BOUND      0u     /* "you are wired" — arms a node's start barrier */
#define SIM_ELABORATED 1u     /* "I am running" — flows UP the readiness wave   */
#define SIM_STARTED    2u
#define SIM_STOPPED    5u
#define CONFIG_OP_SET  1u

enum { K_INPROC, K_SHM, K_ZENOH };

typedef fss_transport_t *(*create_fn_t)(const char *);
typedef void             (*destroy_fn_t)(fss_transport_t *);
typedef void             (*set_sink_fn_t)(fss_transport_t *, fss_endpoint_t *);

typedef struct {
    void          *dl;
    create_fn_t    create;
    destroy_fn_t   destroy;
    set_sink_fn_t  set_sink;   /* shm/zenoh only (NULL for inproc) */
} transport_lib;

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

static int load_transport(const char *plugin, transport_lib *lib)
{
    memset(lib, 0, sizeof(*lib));
    lib->dl = dlopen(plugin, RTLD_NOW | RTLD_LOCAL);
    if (!lib->dl) { fprintf(stderr, "[FAIL] dlopen %s: %s\n", plugin, dlerror()); return 1; }
    lib->create  = (create_fn_t) dlsym(lib->dl, "fss_transport_create");
    lib->destroy = (destroy_fn_t)dlsym(lib->dl, "fss_transport_destroy");
    if (!lib->create || !lib->destroy) { fprintf(stderr, "[FAIL] dlsym factory: %s\n", dlerror()); return 1; }
    void *s = dlsym(lib->dl, "fss_shm_set_sink");
    if (!s) s = dlsym(lib->dl, "fss_zenoh_set_sink");
    lib->set_sink = (set_sink_fn_t)s;   /* NULL for inproc */
    return 0;
}

/* Rendezvous names, computed in the parent (inherited across fork).  Each channel
 * has a SHM segment name and a zenoh KEY-expression (the multiplexer); zenoh
 * connectivity is NOT per channel — all a process's zenoh channels share ONE
 * session that meets its peers at the single rendezvous endpoint `zrv`. */
typedef struct {
    /* hop1 (init<->ctrl): data round-trip + two time channels + one sim channel */
    char shm_d1[64];   char zkey_d1[64];   /* data init->ctrl */
    char shm_t1a[64];  char zkey_t1a[64];  /* time init->ctrl */
    char shm_t1b[64];  char zkey_t1b[64];  /* time ctrl->init */
    char shm_s1[64];   char zkey_s1[64];   /* sim  ctrl->init (UP) */
    /* hop2 (ctrl<->dev): data one-way + two time channels + one sim channel */
    char shm_d2[64];   char zkey_d2[64];   /* data ctrl->dev */
    char shm_t2a[64];  char zkey_t2a[64];  /* time ctrl->dev */
    char shm_t2b[64];  char zkey_t2b[64];  /* time dev->ctrl */
    char shm_s2[64];   char zkey_s2[64];   /* sim  dev->ctrl (UP) */
    char shm_cfg2[64]; char zkey_cfg2[64]; /* config dev pull (RR) */
    char zrv[64];                          /* the ONE zenoh rendezvous endpoint */
} names_t;

/* This process's zenoh rendezvous ROLE on the shared session: "listen" for the
 * controller-host (the star centre), "connect" for the init-host and dev (the
 * leaves), NULL if this process speaks no zenoh.  Set once per process before any
 * zenoh transport is created; read by server_config/client_config.  Decoupled from
 * the per-channel server/client role (which is set_sink vs bind, orthogonal to who
 * opened the TCP link). */
static const char *g_zrole = NULL;

/* server (creator/listener) cfg for a channel.  For zenoh the listen/connect is the
 * PROCESS rendezvous role (g_zrole) at the one endpoint `zrv`, not a per-channel
 * port; the key + pubsub flag stay per channel. */
static void server_config(int kind, int roundtrip, const char *shm, const char *zkey,
                          const char *zrv, char *out, size_t n)
{
    if (kind == K_SHM)
        snprintf(out, n, "%s:%s", roundtrip ? "create-rr" : "create", shm);
    else
        snprintf(out, n, "key=%s;%s%s=%s", zkey, roundtrip ? "" : "pubsub;", g_zrole, zrv);
}
static void client_config(int kind, int roundtrip, const char *shm, const char *zkey,
                          const char *zrv, char *out, size_t n)
{
    if (kind == K_SHM)
        snprintf(out, n, "%s:%s", roundtrip ? "attach-rr" : "attach", shm);
    else
        snprintf(out, n, "key=%s;%s%s=%s", zkey, roundtrip ? "" : "pubsub;", g_zrole, zrv);
}
static void bind_locator(int kind, const char *shm, const char *zkey, const char *ep,
                         char *out, size_t n)
{
    if (kind == K_SHM) snprintf(out, n, "%s/%s", shm, ep);
    else               snprintf(out, n, "%s", zkey);
}

static fss_transport_t *create_retry(transport_lib *lib, int kind, const char *cfg)
{
    if (kind == K_INPROC) return lib->create(cfg);
    int tries = (kind == K_SHM) ? 400 : 40;
    fss_transport_t *t = NULL;
    for (int i = 0; i < tries && !t; i++) { t = lib->create(cfg); if (!t) msleep(5); }
    return t;
}

typedef struct { fss_endpoint_t *inner; volatile int *count; } counting_ctx;
static int counting_receive(void *self, fss_carrier_t *c)
{
    counting_ctx *cs = (counting_ctx *)self;
    int rc = (cs->inner && cs->inner->receive)
                 ? cs->inner->receive(cs->inner->self, c) : FSS_SEND_NO_RECEIVER;
    if (rc == FSS_SEND_OK) (*cs->count)++;
    return rc;
}

/* Each protocol travels on its OWN channel — time::window on fss/time (one-way,
 * fire-and-forget), sim::event on fss/sim (a dedicated, delivery-confirmed lifecycle
 * link), data on its data channel.  A receiver's transport sink is the destination
 * endpoint directly; there is no per-carrier demultiplexer.  The frame oracle counts
 * via counting_receive on the data sink. */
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
    /* A carrier ALWAYS carries its meta to the artefact (the binding walks it for
     * the atom; the id is only a cache key).  In-process delivery → attach directly. */
    c.meta_ptr = (void *)FSS_SIM_META; c.meta_size = FSS_SIM_META_LEN;
    sim->receive(sim->self, &c);
}

/* Federation status latch.  The HEAD (initiator — always hosted in THIS process)
 * announces its lifecycle UP to the orchestrator on its fss/sim SEND, which we
 * install as this receiver.  Elaborated => the whole upward readiness wave
 * completed (every node is running, transports matched) => federation running.
 * Stopped => federation done.  The orchestrator waits on these, NOT on probing
 * the data plane, so the time window is never used as a readiness signal. */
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

/* Wait for a volatile flag the head sets from its kernel thread (federation
 * ready/done), bounded.  Returns 1 if observed within timeout_ms. */
static int wait_for_flag(volatile int *flag, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5) {
        if (*flag) return 1;
        msleep(5);
    }
    return *flag;
}

/* Build the run's config JSON (the orchestrator IS the configurator).  Carries
 * the keys every CAN model understands; a model ignores keys it doesn't.  Kept
 * within the 40-byte config::ParamValue slot. */
static void build_config_json(int frames, int period_us, char *out, size_t n)
{
    if (period_us > 0) snprintf(out, n, "{\"frames\":%d,\"period_us\":%d}", frames, period_us);
    else               snprintf(out, n, "{\"frames\":%d}", frames);
}

/* The orchestrator is the SOLE configurator: a SINGLE fss/config RESPONDER that
 * every node QUERIES (config::param_request{Get}) at wiring.  Installed as a
 * node's fss/config send (directly for in-proc, like the fed-status latch; via a
 * round-trip transport for a child), so many nodes fan IN to this one responder.
 * Fills config::ParamValue (the run JSON) + config::Status=Ok into the caller's
 * carrier in place; the transport ships the mutated carrier back as the reply.
 * Layout per param_request.jsonnet: ParamValue 40B@16, Status u32@56.  self = the
 * run JSON string. */
static int config_responder(void *self, fss_carrier_t *c)
{
    const char *json = (const char *)self;
    if (!c || !c->data_ptr || c->data_size < 60 || !json) return FSS_SEND_NO_RECEIVER;
    uint8_t *base = (uint8_t *)c->data_ptr;
    size_t len = strlen(json);
    if (len > 39) len = 39;                 /* fits the 40-byte ParamValue slot */
    memset(base + 16, 0, 40); memcpy(base + 16, json, len);   /* ParamValue = JSON */
    uint32_t ok = 0; memcpy(base + 56, &ok, sizeof(ok));      /* config::Status = Ok */
    return FSS_SEND_OK;
}

/* In-proc fan-in config: install the orchestrator's responder as this node's
 * fss/config send (the node pulls on wiring).  Mirrors the manual send-install
 * used for the fed-status latch — no transport needed for a co-hosted node. */
static void wire_local_config(fss_endpoint_t *cfg, const char *json)
{
    if (!cfg) return;
    cfg->send = config_responder; cfg->send_ctx = (void *)json;
}

/* ───────────────────── DEVICE child (hop2 cross) ─────────────────────────
 * Hosts the device.  Creates:
 *   - t_data : hop2 data server, sink = dev/can_rx (one-way; receives frames)
 *   - t_time_in : a time server, sink = dev/fss/time (receives ctrl windows)
 *   - t_time_out: a time client, binds dev/fss/time.send → ctrl (sends windows)
 * The device originates windows on its fss/time endpoint (send installed by the
 * t_time_out bind) and receives ctrl windows on the same endpoint (its receive
 * is the t_time_in sink).  Note the SAME endpoint is both a sink target and has
 * its send installed — different transport instances, one each direction. */
static int run_device_child(int hop2_kind, const char *hop2_plugin, const char *device,
                            const names_t *nm, int frames, int period_us)
{
    g_zrole = "connect";   /* the device is a star LEAF: it connects to the ctrl-host */
    transport_lib lib;
    if (load_transport(hop2_plugin, &lib)) _exit(1);

    char cfg[256];
    server_config(hop2_kind, FSS_CAN_ROUND_TRIP, nm->shm_d2, nm->zkey_d2, nm->zrv, cfg, sizeof(cfg));
    fss_transport_t *t_data = create_retry(&lib, hop2_kind, cfg);
    if (!t_data) { fprintf(stderr, "[FAIL] dev child: data create(%s)\n", cfg); _exit(1); }

    char opend[600]; snprintf(opend, sizeof(opend), "dev=%s", device);
    fss_node_t *dev = t_data->open(t_data->self, opend);
    if (!dev) { fprintf(stderr, "[FAIL] dev child: open\n"); _exit(1); }
    fss_endpoint_t *can_rx   = t_data->get_endpoint(t_data->self, dev, "can_rx");
    fss_endpoint_t *dev_time = t_data->get_endpoint(t_data->self, dev, "fss/time");
    fss_endpoint_t *sim      = t_data->get_endpoint(t_data->self, dev, "fss/sim");
    fss_endpoint_t *dev_cfg  = t_data->get_endpoint(t_data->self, dev, "fss/config");
    if (!can_rx || !dev_time) { fprintf(stderr, "[FAIL] dev child: endpoints\n"); _exit(1); }

    /* data sink: count frames into the device's can_rx. */
    volatile int count = 0;
    counting_ctx cs = { can_rx, &count };
    fss_endpoint_t sink; memset(&sink, 0, sizeof(sink));
    sink.self = &cs; sink.receive = counting_receive;
    if (!lib.set_sink) { fprintf(stderr, "[FAIL] dev child: no set_sink\n"); _exit(1); }
    lib.set_sink(t_data, &sink);

    /* TIME inbound: a one-way server; sink = dev/fss/time directly (windows only —
     * sim-status rides its OWN channel now, never the time link). */
    char cfgti[256];
    server_config(hop2_kind, FSS_TIME_ROUND_TRIP, nm->shm_t2a, nm->zkey_t2a, nm->zrv, cfgti, sizeof(cfgti));
    fss_transport_t *t_time_in = create_retry(&lib, hop2_kind, cfgti);
    if (!t_time_in) { fprintf(stderr, "[FAIL] dev child: time-in create\n"); _exit(1); }
    lib.set_sink(t_time_in, dev_time);

    /* TIME outbound: a one-way client; bind dev/fss/time.send → ctrl's time
     * server (so the device's window origination reaches the controller).  The
     * window is fire-and-forget (time-sync spec): one-way, no reply ring. */
    char cfgto[256];
    client_config(hop2_kind, FSS_TIME_ROUND_TRIP, nm->shm_t2b, nm->zkey_t2b, nm->zrv, cfgto, sizeof(cfgto));
    fss_transport_t *t_time_out = create_retry(&lib, hop2_kind, cfgto);
    if (!t_time_out) { fprintf(stderr, "[FAIL] dev child: time-out create\n"); _exit(1); }
    char blt[128]; bind_locator(hop2_kind, nm->shm_t2b, nm->zkey_t2b, "fss/time", blt, sizeof(blt));
    if (t_time_out->bind(t_time_out->self, dev_time, blt) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] dev child: bind dev/fss/time -> %s\n", blt); _exit(1);
    }

    /* SIM outbound (dev->ctrl, UP): a round-trip (delivery-confirmed) client on its
     * OWN channel.  Bind dev/fss/sim.send → ctrl/fss/sim/dev (the controller's
     * downstream sink for this device), so the device's Elaborated is never lost. */
    char cfgso[256];
    client_config(hop2_kind, FSS_SIM_ROUND_TRIP, nm->shm_s2, nm->zkey_s2, nm->zrv, cfgso, sizeof(cfgso));
    fss_transport_t *t_sim_out = create_retry(&lib, hop2_kind, cfgso);
    if (!t_sim_out) { fprintf(stderr, "[FAIL] dev child: sim-out create\n"); _exit(1); }
    char bls[128]; bind_locator(hop2_kind, nm->shm_s2, nm->zkey_s2, "fss/sim/dev", bls, sizeof(bls));
    if (!sim || t_sim_out->bind(t_sim_out->self, sim, bls) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] dev child: bind dev/fss/sim -> %s\n", bls); _exit(1);
    }

    /* CONFIG pull (fan-in): a hop2 ROUND-TRIP client whose send is bound to the
     * orchestrator's single config responder (the server lives on the controller's
     * host — the parent for inproc_shm, the ctrl child for shm_shm).  The device's
     * binding issues a config::param_request{Get} on dev/fss/config at SIM_BOUND and
     * applies the in-place reply — the wire form of the in-proc pull, replacing the
     * old child-side push.  Created LAST (after this child's own servers are up) so
     * the cross-process create order cannot deadlock: the host's t2a client attaches
     * our time server before we block attaching its config server.  `frames` below
     * is the child's OWN completion-wait bound (inherited via fork — not node config). */
    char cfgc[256];
    client_config(hop2_kind, FSS_CONFIG_ROUND_TRIP, nm->shm_cfg2, nm->zkey_cfg2, nm->zrv, cfgc, sizeof(cfgc));
    fss_transport_t *t_cfg = create_retry(&lib, hop2_kind, cfgc);
    if (!t_cfg) { fprintf(stderr, "[FAIL] dev child: config create\n"); _exit(1); }
    char blc[128]; bind_locator(hop2_kind, nm->shm_cfg2, nm->zkey_cfg2, "fss/config", blc, sizeof(blc));
    if (dev_cfg && t_cfg->bind(t_cfg->self, dev_cfg, blc) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] dev child: bind dev/fss/config -> %s\n", blc); _exit(1);
    }

    /* Sink: no downstream peers, so on "wired" it runs at once and announces
     * Elaborated UP to the controller on its dedicated fss/sim channel — the foot
     * of the readiness wave. */
    local_sim(sim, SIM_BOUND);
    int ok = wait_for_count(&count, frames, 10000);
    /* give teardown windows a moment to propagate before tearing transports */
    msleep(200);
    local_sim(sim, SIM_STOPPED);
    /* Teardown order has TWO opposite constraints per fss/time channel:
     *  - INBOUND transports whose reader sinks INTO dev (t_time_in → dev/fss/time)
     *    must be destroyed BEFORE the node is freed, else the reader dispatches into
     *    a freed endpoint (UAF → SIGBUS).
     *  - OUTBOUND transports the dev clock thread SENDS THROUGH (t_time_out) must
     *    OUTLIVE that thread; close(dev) is what joins it, so destroy t_time_out
     *    AFTER close.  (close also joins t_data's own reader first.)
     * So: destroy inbound → close(node) → destroy outbound → destroy data. */
    lib.destroy(t_time_in);
    t_data->close(t_data->self, dev);
    lib.destroy(t_time_out);
    lib.destroy(t_sim_out);
    lib.destroy(t_cfg);     /* config client: dev sent through it at wiring; idle since */
    lib.destroy(t_data);
    if (!ok) fprintf(stderr, "[FAIL] dev child: count=%d/%d\n", count, frames);
    _exit(ok ? 0 : 1);
}

/* ───────────────────── CONTROLLER child (hop1 cross) ──────────────────────
 * Hosts the controller.  Always: hop1 data server (sink = ctrl/tx).
 * fss/time peer 0 ("fss/time") ⇄ initiator; peer 1 ("fss/time/dev") ⇄ device.
 * Downstream (hop2) is either inproc co-host or a cross client (frames + time).
 */
static int run_controller_child(int hop1_kind, const char *hop1_plugin,
                                 int hop2_kind, const char *hop2_plugin,
                                 const char *controller, const char *device,
                                 const names_t *nm, int frames, int period_us)
{
    g_zrole = "listen";   /* the controller-host is the star CENTRE: init + dev connect to it */
    transport_lib l1;
    if (load_transport(hop1_plugin, &l1)) _exit(1);

    /* hop1 DATA server (round-trip), sink = ctrl/tx. */
    char cfg1[256];
    server_config(hop1_kind, FSS_TLM_ROUND_TRIP, nm->shm_d1, nm->zkey_d1, nm->zrv, cfg1, sizeof(cfg1));
    fss_transport_t *t1 = create_retry(&l1, hop1_kind, cfg1);
    if (!t1) { fprintf(stderr, "[FAIL] ctrl child: data create(%s)\n", cfg1); _exit(1); }

    char openc[600]; snprintf(openc, sizeof(openc), "ctrl=%s", controller);
    fss_node_t *ctrl = t1->open(t1->self, openc);
    if (!ctrl) { fprintf(stderr, "[FAIL] ctrl child: open ctrl\n"); _exit(1); }
    fss_endpoint_t *tx        = t1->get_endpoint(t1->self, ctrl, "tx");
    fss_endpoint_t *can_tx    = t1->get_endpoint(t1->self, ctrl, "can_tx");
    fss_endpoint_t *ctrl_t0   = t1->get_endpoint(t1->self, ctrl, "fss/time");      /* init peer */
    fss_endpoint_t *ctrl_t1   = t1->get_endpoint(t1->self, ctrl, "fss/time/dev");  /* dev peer */
    fss_endpoint_t *ctrl_sim  = t1->get_endpoint(t1->self, ctrl, "fss/sim");          /* UP report */
    fss_endpoint_t *ctrl_sim_dev = t1->get_endpoint(t1->self, ctrl, "fss/sim/dev");   /* dev's Elaborated sink */
    fss_endpoint_t *ctrl_cfg  = t1->get_endpoint(t1->self, ctrl, "fss/config");
    if (!tx || !can_tx || !ctrl_t0 || !ctrl_t1) { fprintf(stderr, "[FAIL] ctrl child: endpoints\n"); _exit(1); }
    /* The run JSON (frames/period inherited via fork) — this child is the config
     * SOURCE for its co-hosted node(s) and, when the device is its own child
     * (shm_shm), the responder server it pulls from.  The controller PULLs locally. */
    char cfg_json_c[64]; build_config_json(frames, period_us, cfg_json_c, sizeof(cfg_json_c));
    wire_local_config(ctrl_cfg, cfg_json_c);

    /* hop1 data sink = ctrl/tx (counts forwarded frames; receives init writes). */
    volatile int count = 0;
    counting_ctx cs = { tx, &count };
    fss_endpoint_t sink; memset(&sink, 0, sizeof(sink));
    sink.self = &cs; sink.receive = counting_receive;
    if (!l1.set_sink) { fprintf(stderr, "[FAIL] ctrl child: no set_sink\n"); _exit(1); }
    l1.set_sink(t1, &sink);

    /* hop1 TIME inbound: server, sink = ctrl/fss/time (init -> ctrl windows). */
    char cfg_t1a[256];
    server_config(hop1_kind, FSS_TIME_ROUND_TRIP, nm->shm_t1a, nm->zkey_t1a, nm->zrv, cfg_t1a, sizeof(cfg_t1a));
    fss_transport_t *t1a = create_retry(&l1, hop1_kind, cfg_t1a);
    if (!t1a) { fprintf(stderr, "[FAIL] ctrl child: t1a create\n"); _exit(1); }
    /* init->ctrl TIME link: windows only → ctrl/fss/time (sim-status is on its own
     * channel now, never the time link). */
    l1.set_sink(t1a, ctrl_t0);

    /* hop1 TIME outbound: client, bind ctrl/fss/time.send -> init (ctrl->init). */
    char cfg_t1b[256];
    client_config(hop1_kind, FSS_TIME_ROUND_TRIP, nm->shm_t1b, nm->zkey_t1b, nm->zrv, cfg_t1b, sizeof(cfg_t1b));
    fss_transport_t *t1b = create_retry(&l1, hop1_kind, cfg_t1b);
    if (!t1b) { fprintf(stderr, "[FAIL] ctrl child: t1b create\n"); _exit(1); }
    char bl_t1b[128]; bind_locator(hop1_kind, nm->shm_t1b, nm->zkey_t1b, "fss/time", bl_t1b, sizeof(bl_t1b));
    if (t1b->bind(t1b->self, ctrl_t0, bl_t1b) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/time -> %s\n", bl_t1b); _exit(1);
    }

    /* hop1 SIM outbound (ctrl->init, UP): round-trip (delivery-confirmed) client on
     * its OWN channel; bind ctrl/fss/sim.send → init/fss/sim/ctrl. */
    char cfg_s1[256];
    client_config(hop1_kind, FSS_SIM_ROUND_TRIP, nm->shm_s1, nm->zkey_s1, nm->zrv, cfg_s1, sizeof(cfg_s1));
    fss_transport_t *s1 = create_retry(&l1, hop1_kind, cfg_s1);
    if (!s1) { fprintf(stderr, "[FAIL] ctrl child: s1 create\n"); _exit(1); }
    char bl_s1[128]; bind_locator(hop1_kind, nm->shm_s1, nm->zkey_s1, "fss/sim/ctrl", bl_s1, sizeof(bl_s1));
    if (!ctrl_sim || s1->bind(s1->self, ctrl_sim, bl_s1) != FSS_SEND_OK) {
        fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/sim -> %s\n", bl_s1); _exit(1);
    }

    /* hop2 downstream */
    transport_lib l2; fss_transport_t *t2 = NULL;       /* data */
    transport_lib l2t; fss_transport_t *t2a = NULL, *t2b = NULL, *s2sv = NULL; /* time in/out + sim in */
    fss_transport_t *cfgsv_c = NULL;             /* hop2 config responder server (shm_shm) */
    fss_endpoint_t cfg_sink_c; memset(&cfg_sink_c, 0, sizeof(cfg_sink_c));
    int l2t_loaded = 0;
    if (hop2_kind == K_INPROC) {
        if (load_transport(hop2_plugin, &l2)) _exit(1);
        t2 = l2.create(NULL);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: inproc create\n"); _exit(1); }
        char opend[600]; snprintf(opend, sizeof(opend), "dev=%s", device);
        fss_node_t *dev = t2->open(t2->self, opend);
        if (!dev) { fprintf(stderr, "[FAIL] ctrl child: open dev\n"); _exit(1); }
        fss_endpoint_t *dev_can_rx = t2->get_endpoint(t2->self, dev, "can_rx");
        fss_endpoint_t *dev_time   = t2->get_endpoint(t2->self, dev, "fss/time");
        fss_endpoint_t *dev_sim    = t2->get_endpoint(t2->self, dev, "fss/sim");
        if (!dev_can_rx || !dev_time) { fprintf(stderr, "[FAIL] ctrl child: dev eps\n"); _exit(1); }
        /* device co-hosted here: it PULLs config from this child's local responder
         * (the same in-proc fan-in install the parent uses for its co-hosted nodes). */
        wire_local_config(t2->get_endpoint(t2->self, dev, "fss/config"), cfg_json_c);
        if (t2->bind(t2->self, can_tx, "dev/can_rx") != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind can_tx -> dev/can_rx\n"); _exit(1);
        }
        /* inproc fss/time both directions, windows only.  ctrl→dev via t2 (knows
         * dev).  dev→ctrl: ctrl lives on t1 (the cross hop1 transport, no local
         * inproc delivery), so wire the identity send=peer->receive by hand. */
        if (t2->bind(t2->self, ctrl_t1, "dev/fss/time") != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/time/dev -> dev\n"); _exit(1);
        }
        dev_time->send = ctrl_t1->receive;  dev_time->send_ctx = ctrl_t1->self;   /* dev->ctrl time */
        /* inproc SIM dev->ctrl (UP), separate channel: dev/fss/sim.send → ctrl's
         * downstream sink ctrl/fss/sim/dev (identity send=receive). */
        if (!ctrl_sim_dev || !dev_sim) { fprintf(stderr, "[FAIL] ctrl child: sim eps\n"); _exit(1); }
        dev_sim->send = ctrl_sim_dev->receive;  dev_sim->send_ctx = ctrl_sim_dev->self;
        /* dev is the sink: "wired" runs it now; it announces Elaborated UP to ctrl
         * on the dedicated fss/sim link, the foot of the wave inside this child. */
        local_sim(dev_sim, SIM_BOUND);
    } else {
        /* Cross hop2: data one-way client + two time channels. */
        if (load_transport(hop2_plugin, &l2)) _exit(1);
        char cfg2[256];
        client_config(hop2_kind, FSS_CAN_ROUND_TRIP, nm->shm_d2, nm->zkey_d2, nm->zrv, cfg2, sizeof(cfg2));
        t2 = create_retry(&l2, hop2_kind, cfg2);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: hop2 data client\n"); _exit(1); }
        char bl[128]; bind_locator(hop2_kind, nm->shm_d2, nm->zkey_d2, "can_rx", bl, sizeof(bl));
        if (hop2_kind == K_ZENOH) msleep(1000);
        if (t2->bind(t2->self, can_tx, bl) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind can_tx -> %s\n", bl); _exit(1);
        }

        l2t = l2; l2t_loaded = 1;  /* same plugin, reuse fns */
        /* TIME inbound (dev->ctrl): server, sink = ctrl/fss/time/dev. */
        char cfg_t2b[256];
        server_config(hop2_kind, FSS_TIME_ROUND_TRIP, nm->shm_t2b, nm->zkey_t2b, nm->zrv, cfg_t2b, sizeof(cfg_t2b));
        t2b = create_retry(&l2t, hop2_kind, cfg_t2b);
        if (!t2b) { fprintf(stderr, "[FAIL] ctrl child: t2b create\n"); _exit(1); }
        /* dev->ctrl TIME link: windows only → ctrl/fss/time/dev (sim on its own). */
        l2t.set_sink(t2b, ctrl_t1);
        /* TIME outbound (ctrl->dev): client, bind ctrl/fss/time/dev.send -> dev. */
        char cfg_t2a[256];
        client_config(hop2_kind, FSS_TIME_ROUND_TRIP, nm->shm_t2a, nm->zkey_t2a, nm->zrv, cfg_t2a, sizeof(cfg_t2a));
        t2a = create_retry(&l2t, hop2_kind, cfg_t2a);
        if (!t2a) { fprintf(stderr, "[FAIL] ctrl child: t2a create\n"); _exit(1); }
        char bl_t2a[128]; bind_locator(hop2_kind, nm->shm_t2a, nm->zkey_t2a, "fss/time", bl_t2a, sizeof(bl_t2a));
        if (t2a->bind(t2a->self, ctrl_t1, bl_t2a) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/time/dev -> %s\n", bl_t2a); _exit(1);
        }
        /* hop2 SIM inbound (dev->ctrl, UP): round-trip server on its OWN channel;
         * sink = ctrl/fss/sim/dev (this controller's downstream sink for the
         * device's Elaborated). */
        char cfg_s2[256];
        server_config(hop2_kind, FSS_SIM_ROUND_TRIP, nm->shm_s2, nm->zkey_s2, nm->zrv, cfg_s2, sizeof(cfg_s2));
        s2sv = create_retry(&l2t, hop2_kind, cfg_s2);
        if (!s2sv) { fprintf(stderr, "[FAIL] ctrl child: s2 create\n"); _exit(1); }
        if (!ctrl_sim_dev) { fprintf(stderr, "[FAIL] ctrl child: no fss/sim/dev\n"); _exit(1); }
        l2t.set_sink(s2sv, ctrl_sim_dev);
        /* hop2 CONFIG (dev pull): round-trip server, sink = the config responder
         * seeded with the run JSON.  The device child binds its fss/config.send here
         * and pulls at wiring — this child is the device's hop2 config source. */
        char cfg_cfg2[256];
        server_config(hop2_kind, FSS_CONFIG_ROUND_TRIP, nm->shm_cfg2, nm->zkey_cfg2, nm->zrv, cfg_cfg2, sizeof(cfg_cfg2));
        cfgsv_c = create_retry(&l2t, hop2_kind, cfg_cfg2);
        if (!cfgsv_c) { fprintf(stderr, "[FAIL] ctrl child: config create\n"); _exit(1); }
        cfg_sink_c.self = cfg_json_c; cfg_sink_c.receive = config_responder;
        l2t.set_sink(cfgsv_c, &cfg_sink_c);
    }

    /* Relay: "wired" arms it, but it runs only once its downstream (the device)
     * reports Elaborated on ctrl/fss/sim/dev; it then announces Elaborated UP to the
     * initiator on its own fss/sim channel (sink at the parent = init/fss/sim/ctrl). */
    local_sim(ctrl_sim, SIM_BOUND);
    int ok = wait_for_count(&count, frames, 10000);
    msleep(200);
    local_sim(ctrl_sim, SIM_STOPPED);
    /* Teardown order has TWO opposite constraints per fss/time channel (see
     * run_device_child): INBOUND transports whose reader sinks INTO ctrl (t1a →
     * ctrl/fss/time, t2b → ctrl/fss/time/dev) must be destroyed BEFORE the node is
     * freed (reader-into-freed-endpoint UAF → SIGBUS).  OUTBOUND transports the
     * ctrl clock thread SENDS THROUGH (t1b → init, t2a → dev) must OUTLIVE that
     * thread, which close(ctrl) joins — so destroy them AFTER close.  The sim
     * channels follow the same rule: inbound s2sv (dev->ctrl, sinks into ctrl)
     * before close; outbound s1 (ctrl->init, the kernel reports through it) after.
     * Data t2 and the host transport t1 go last. */
    l1.destroy(t1a);
    if (t2b) l2t.destroy(t2b);
    if (s2sv) l2t.destroy(s2sv);
    if (cfgsv_c) l2t.destroy(cfgsv_c);
    t1->close(t1->self, ctrl);
    l1.destroy(t1b);
    if (t2a) l2t.destroy(t2a);
    if (s1) l1.destroy(s1);
    if (t2) l2.destroy(t2);
    l1.destroy(t1);
    (void)l2t_loaded;
    if (!ok) fprintf(stderr, "[FAIL] ctrl child: forwarded=%d/%d\n", count, frames);
    _exit(ok ? 0 : 1);
}

static int all_children_ok(pid_t *pids, int n)
{
    int ok = 1;
    for (int i = 0; i < n; i++) {
        int ws = 0;
        if (waitpid(pids[i], &ws, 0) < 0 || !WIFEXITED(ws) || WEXITSTATUS(ws) != 0) ok = 0;
    }
    return ok;
}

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

    int cross1 = (hop1_kind != K_INPROC);
    int cross2 = (hop2_kind != K_INPROC);

    /* This (parent) process's zenoh rendezvous role.  It always hosts the initiator;
     * with hop1==zenoh it CONNECTs to the controller child (a leaf); with hop1==inproc
     * it co-hosts the controller and (for hop2==zenoh) is the star CENTRE → LISTEN.
     * Otherwise it speaks no zenoh.  Children override this in their own entry. */
    g_zrole = (hop1_kind == K_ZENOH) ? "connect"
            : (hop1_kind == K_INPROC && hop2_kind == K_ZENOH) ? "listen"
            : NULL;

    names_t nm;
    long pid = (long)getpid();
    snprintf(nm.shm_d1,  64, "x%ld_d1",  pid);  snprintf(nm.shm_t1a, 64, "x%ld_t1a", pid);
    snprintf(nm.shm_t1b, 64, "x%ld_t1b", pid);  snprintf(nm.shm_d2,  64, "x%ld_d2",  pid);
    snprintf(nm.shm_t2a, 64, "x%ld_t2a", pid);  snprintf(nm.shm_t2b, 64, "x%ld_t2b", pid);
    snprintf(nm.shm_s1,  64, "x%ld_s1",  pid);  snprintf(nm.shm_s2,  64, "x%ld_s2",  pid);
    snprintf(nm.shm_cfg2,64, "x%ld_cfg2",pid);
    snprintf(nm.zkey_d1, 64, "fss/x%ld/d1",  pid); snprintf(nm.zkey_t1a, 64, "fss/x%ld/t1a", pid);
    snprintf(nm.zkey_t1b,64, "fss/x%ld/t1b", pid); snprintf(nm.zkey_d2,  64, "fss/x%ld/d2",  pid);
    snprintf(nm.zkey_t2a,64, "fss/x%ld/t2a", pid); snprintf(nm.zkey_t2b, 64, "fss/x%ld/t2b", pid);
    snprintf(nm.zkey_s1, 64, "fss/x%ld/s1",  pid); snprintf(nm.zkey_s2,  64, "fss/x%ld/s2",  pid);
    snprintf(nm.zkey_cfg2,64,"fss/x%ld/cfg2",pid);
    /* ONE zenoh rendezvous TCP port per run, keyed by pid to avoid cross-run
     * clashes.  All a process's zenoh channels share one session that meets its
     * peers here; the controller-host listens, the others connect.  21000 +
     * (pid % 40000) stays well within 65535. */
    snprintf(nm.zrv, 64, "tcp/127.0.0.1:%d", 21000 + (int)(pid % 40000));

    pid_t kids[2]; int nkids = 0;

    if (cross2) {
        pid_t dev_pid = fork();
        if (dev_pid < 0) { perror("fork dev"); return 1; }
        if (dev_pid == 0) run_device_child(hop2_kind, hop2_plugin, device, &nm, frames, period_us);
        kids[nkids++] = dev_pid;
    }
    if (cross1) {
        pid_t ctrl_pid = fork();
        if (ctrl_pid < 0) { perror("fork ctrl"); return 1; }
        if (ctrl_pid == 0)
            run_controller_child(hop1_kind, hop1_plugin, hop2_kind, hop2_plugin,
                                 controller, device, &nm, frames, period_us);
        kids[nkids++] = ctrl_pid;
    }

    int rc = 1;
    transport_lib up;   fss_transport_t *tu = NULL;     /* hop1 data (hosts init) */
    transport_lib upt;  fss_transport_t *ta = NULL, *tb = NULL; int upt_loaded = 0; /* hop1 time */
    transport_lib down; fss_transport_t *td = NULL; int have_down = 0;  /* hop2 (all-inproc) */
    fss_node_t *init_node = NULL, *ctrl_node = NULL, *dev_node = NULL;
    fss_endpoint_t *init_sim = NULL, *ctrl_sim = NULL, *dev_sim = NULL;
    fss_endpoint_t *init_sim_ctrl = NULL;   /* init's downstream sink (ctrl's Elaborated) */
    fss_endpoint_t *ctrl_sim_dev  = NULL;   /* ctrl's downstream sink (dev's Elaborated) */
    volatile int dev_count = 0;
    counting_ctx dev_cs = { NULL, NULL };
    /* Dedicated sim-channel servers (cross hops only): sv1 receives ctrl's Elaborated
     * into init/fss/sim/ctrl; sv2 receives dev's Elaborated into ctrl/fss/sim/dev (when
     * the controller is co-hosted here and the device is a child).  init is the source:
     * it announces the federation's status to the orchestrator on init/fss/sim's SEND. */
    fss_transport_t *sv1 = NULL, *sv2 = NULL;
    /* hop2 config responder server (when the device is a child of THIS process, i.e.
     * the controller is co-hosted here): the device pulls its config here. */
    fss_transport_t *cfgsv = NULL;
    fss_endpoint_t cfg_sink2; memset(&cfg_sink2, 0, sizeof(cfg_sink2));
    /* The federation latch the head writes (Elaborated => running, Stopped => done). */
    fed_status fed = { 0, 0 };

    if (load_transport(hop1_plugin, &up)) goto pdone;
    if (!cross1) {
        tu = up.create(NULL);
    } else {
        char cfg1[256];
        client_config(hop1_kind, FSS_TLM_ROUND_TRIP, nm.shm_d1, nm.zkey_d1, nm.zrv, cfg1, sizeof(cfg1));
        tu = create_retry(&up, hop1_kind, cfg1);
    }
    if (!tu) { fprintf(stderr, "[FAIL] principle: hop1 data create\n"); goto pdone; }

    {
        char openi[600]; snprintf(openi, sizeof(openi), "init=%s", initiator);
        init_node = tu->open(tu->self, openi);
    }
    if (!init_node) { fprintf(stderr, "[FAIL] principle: open initiator\n"); goto pdone; }

    fss_endpoint_t *init_socket = tu->get_endpoint(tu->self, init_node, "socket");
    fss_endpoint_t *init_time   = tu->get_endpoint(tu->self, init_node, "fss/time");
    init_sim = tu->get_endpoint(tu->self, init_node, "fss/sim");
    init_sim_ctrl = tu->get_endpoint(tu->self, init_node, "fss/sim/ctrl");  /* ctrl's Elaborated sink */
    if (!init_socket || !init_time) { fprintf(stderr, "[FAIL] principle: init eps\n"); goto pdone; }
    /* The initiator is the federation SOURCE: it reports UP on its fss/sim SEND
     * straight to the orchestrator's status latch (Elaborated => running, Stopped
     * => done).  Its one downstream peer (the controller) reports Elaborated into
     * init/fss/sim/ctrl, so the source runs once the whole chain is up. */
    if (init_sim) { init_sim->send = fed_status_receive; init_sim->send_ctx = &fed; }
    /* The orchestrator is the sole configurator: install its config responder as
     * each co-hosted node's fss/config send (init always; ctrl/dev when inproc).
     * The node PULLS on wiring.  A cross-hop device pulls the SAME responder over a
     * hop2 round-trip config channel (server on whichever process hosts its
     * controller: this one when the controller is co-hosted, else the ctrl child). */
    char cfg_json[64]; build_config_json(frames, period_us, cfg_json, sizeof(cfg_json));
    wire_local_config(tu->get_endpoint(tu->self, init_node, "fss/config"), cfg_json);

    if (!cross1) {
        /* hop1 inproc: co-host controller. */
        char openc[600]; snprintf(openc, sizeof(openc), "ctrl=%s", controller);
        ctrl_node = tu->open(tu->self, openc);
        if (!ctrl_node) { fprintf(stderr, "[FAIL] principle: open controller\n"); goto pdone; }
        fss_endpoint_t *can_tx  = tu->get_endpoint(tu->self, ctrl_node, "can_tx");
        fss_endpoint_t *ctrl_t0 = tu->get_endpoint(tu->self, ctrl_node, "fss/time");
        fss_endpoint_t *ctrl_t1 = tu->get_endpoint(tu->self, ctrl_node, "fss/time/dev");
        ctrl_sim = tu->get_endpoint(tu->self, ctrl_node, "fss/sim");
        ctrl_sim_dev = tu->get_endpoint(tu->self, ctrl_node, "fss/sim/dev");  /* dev's Elaborated sink */
        if (!can_tx || !ctrl_t0 || !ctrl_t1) { fprintf(stderr, "[FAIL] principle: ctrl eps\n"); goto pdone; }
        wire_local_config(tu->get_endpoint(tu->self, ctrl_node, "fss/config"), cfg_json);

        if (!cross2) {
            /* device co-hosted inproc. */
            if (load_transport(hop2_plugin, &down)) goto pdone;
            have_down = 1;
            td = down.create(NULL);
            if (!td) { fprintf(stderr, "[FAIL] principle: hop2 inproc create\n"); goto pdone; }
            char opend[600]; snprintf(opend, sizeof(opend), "dev=%s", device);
            dev_node = td->open(td->self, opend);
            if (!dev_node) { fprintf(stderr, "[FAIL] principle: open device\n"); goto pdone; }
            fss_endpoint_t *dev_can_rx = td->get_endpoint(td->self, dev_node, "can_rx");
            fss_endpoint_t *dev_time   = td->get_endpoint(td->self, dev_node, "fss/time");
            dev_sim = td->get_endpoint(td->self, dev_node, "fss/sim");
            if (!dev_can_rx || !dev_time) { fprintf(stderr, "[FAIL] principle: dev eps\n"); goto pdone; }
            wire_local_config(td->get_endpoint(td->self, dev_node, "fss/config"), cfg_json);
            dev_cs.inner = dev_can_rx; dev_cs.count = &dev_count;
            can_tx->send = counting_receive; can_tx->send_ctx = &dev_cs;
            /* hop2 inproc fss/time both ways (windows only).  A bind resolves its
             * TARGET on the transport that OPENED the target: dev is on td, ctrl on tu. */
            if (td->bind(td->self, ctrl_t1, "dev/fss/time") != FSS_SEND_OK ||
                tu->bind(tu->self, dev_time, "ctrl/fss/time/dev") != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: bind inproc hop2 fss/time\n"); goto pdone;
            }
            /* inproc SIM dev->ctrl (UP), separate channel: dev/fss/sim.send →
             * ctrl/fss/sim/dev (tu knows ctrl, the target). */
            if (!ctrl_sim_dev || tu->bind(tu->self, dev_sim, "ctrl/fss/sim/dev") != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: bind dev/fss/sim -> ctrl/fss/sim/dev\n"); goto pdone;
            }
            /* Sink: "wired" runs the device now; it announces Elaborated UP to the
             * controller on the dedicated fss/sim link — the foot of the wave. */
            local_sim(dev_sim, SIM_BOUND);
        } else {
            /* device across hop2 (its child): data one-way + two time channels. */
            if (load_transport(hop2_plugin, &down)) goto pdone;
            have_down = 1;
            char cfg2[256];
            client_config(hop2_kind, FSS_CAN_ROUND_TRIP, nm.shm_d2, nm.zkey_d2, nm.zrv, cfg2, sizeof(cfg2));
            td = create_retry(&down, hop2_kind, cfg2);
            if (!td) { fprintf(stderr, "[FAIL] principle: hop2 data client\n"); goto pdone; }
            char bl[128]; bind_locator(hop2_kind, nm.shm_d2, nm.zkey_d2, "can_rx", bl, sizeof(bl));
            if (hop2_kind == K_ZENOH) msleep(1000);
            if (td->bind(td->self, can_tx, bl) != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: bind can_tx -> %s\n", bl); goto pdone;
            }
            /* TIME inbound (dev->ctrl): server, sink = ctrl/fss/time/dev. */
            transport_lib l2t; (void)l2t;
            char cfg_t2b[256];
            server_config(hop2_kind, FSS_TIME_ROUND_TRIP, nm.shm_t2b, nm.zkey_t2b, nm.zrv, cfg_t2b, sizeof(cfg_t2b));
            fss_transport_t *t2b = create_retry(&down, hop2_kind, cfg_t2b);
            if (!t2b) { fprintf(stderr, "[FAIL] principle: hop2 t2b create\n"); goto pdone; }
            /* dev->ctrl TIME link (ctrl co-hosted here): windows only → ctrl/fss/time/dev. */
            down.set_sink(t2b, ctrl_t1);
            char cfg_t2a[256];
            client_config(hop2_kind, FSS_TIME_ROUND_TRIP, nm.shm_t2a, nm.zkey_t2a, nm.zrv, cfg_t2a, sizeof(cfg_t2a));
            fss_transport_t *t2a = create_retry(&down, hop2_kind, cfg_t2a);
            if (!t2a) { fprintf(stderr, "[FAIL] principle: hop2 t2a create\n"); goto pdone; }
            char bl_t2a[128]; bind_locator(hop2_kind, nm.shm_t2a, nm.zkey_t2a, "fss/time", bl_t2a, sizeof(bl_t2a));
            if (t2a->bind(t2a->self, ctrl_t1, bl_t2a) != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: bind ctrl/fss/time/dev -> %s\n", bl_t2a); goto pdone;
            }
            /* hop2 SIM inbound (dev->ctrl, UP): round-trip server, sink = ctrl/fss/sim/dev. */
            char cfg_s2[256];
            server_config(hop2_kind, FSS_SIM_ROUND_TRIP, nm.shm_s2, nm.zkey_s2, nm.zrv, cfg_s2, sizeof(cfg_s2));
            sv2 = create_retry(&down, hop2_kind, cfg_s2);
            if (!sv2) { fprintf(stderr, "[FAIL] principle: hop2 s2 create\n"); goto pdone; }
            if (!ctrl_sim_dev) { fprintf(stderr, "[FAIL] principle: no ctrl/fss/sim/dev\n"); goto pdone; }
            down.set_sink(sv2, ctrl_sim_dev);
            /* hop2 CONFIG (dev pull): round-trip server, sink = the single config
             * responder (fan-in target) seeded with the run JSON.  The device child
             * binds its fss/config.send here; its binding pulls at wiring. */
            char cfg_cfg2[256];
            server_config(hop2_kind, FSS_CONFIG_ROUND_TRIP, nm.shm_cfg2, nm.zkey_cfg2, nm.zrv, cfg_cfg2, sizeof(cfg_cfg2));
            cfgsv = create_retry(&down, hop2_kind, cfg_cfg2);
            if (!cfgsv) { fprintf(stderr, "[FAIL] principle: hop2 config create\n"); goto pdone; }
            cfg_sink2.self = cfg_json; cfg_sink2.receive = config_responder;
            down.set_sink(cfgsv, &cfg_sink2);
        }

        /* hop1 data bind (init/socket -> ctrl/tx). */
        if (tu->bind(tu->self, init_socket, "ctrl/tx") != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] principle: bind init/socket -> ctrl/tx\n"); goto pdone;
        }
        /* hop1 inproc fss/time both ways (windows only — both nodes on tu). */
        if (tu->bind(tu->self, init_time, "ctrl/fss/time") != FSS_SEND_OK ||
            tu->bind(tu->self, ctrl_t0, "init/fss/time") != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] principle: bind inproc hop1 fss/time\n"); goto pdone;
        }
        /* inproc SIM ctrl->init (UP), separate channel: ctrl/fss/sim.send →
         * init/fss/sim/ctrl (the source's downstream sink for this controller). */
        if (!ctrl_sim || !init_sim_ctrl ||
            tu->bind(tu->self, ctrl_sim, "init/fss/sim/ctrl") != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] principle: bind ctrl/fss/sim -> init/fss/sim/ctrl\n"); goto pdone;
        }
    } else {
        /* hop1 cross: controller in its child.  Bind init/socket -> remote tx. */
        char bl[128]; bind_locator(hop1_kind, nm.shm_d1, nm.zkey_d1, "tx", bl, sizeof(bl));
        if (hop1_kind == K_ZENOH) msleep(1000);
        if (tu->bind(tu->self, init_socket, bl) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] principle: bind init/socket -> %s\n", bl); goto pdone;
        }
        /* hop1 TIME: inbound (ctrl->init) server, sink = init/fss/time;
         *            outbound (init->ctrl) client, bind init/fss/time.send -> ctrl. */
        if (load_transport(hop1_plugin, &upt)) goto pdone;
        upt_loaded = 1;
        char cfg_t1b[256];
        server_config(hop1_kind, FSS_TIME_ROUND_TRIP, nm.shm_t1b, nm.zkey_t1b, nm.zrv, cfg_t1b, sizeof(cfg_t1b));
        tb = create_retry(&upt, hop1_kind, cfg_t1b);   /* ctrl->init sink */
        if (!tb) { fprintf(stderr, "[FAIL] principle: hop1 t1b create\n"); goto pdone; }
        /* ctrl->init TIME link: windows only → init/fss/time (sim on its own channel). */
        upt.set_sink(tb, init_time);
        char cfg_t1a[256];
        client_config(hop1_kind, FSS_TIME_ROUND_TRIP, nm.shm_t1a, nm.zkey_t1a, nm.zrv, cfg_t1a, sizeof(cfg_t1a));
        ta = create_retry(&upt, hop1_kind, cfg_t1a);   /* init->ctrl send */
        if (!ta) { fprintf(stderr, "[FAIL] principle: hop1 t1a create\n"); goto pdone; }
        char bl_t1a[128]; bind_locator(hop1_kind, nm.shm_t1a, nm.zkey_t1a, "fss/time", bl_t1a, sizeof(bl_t1a));
        if (ta->bind(ta->self, init_time, bl_t1a) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] principle: bind init/fss/time -> %s\n", bl_t1a); goto pdone;
        }
        /* hop1 SIM inbound (ctrl->init, UP): round-trip server on its OWN channel;
         * sink = init/fss/sim/ctrl (the source's downstream sink for the controller).
         * init reports the federation UP to the orchestrator on init/fss/sim's send. */
        char cfg_s1[256];
        server_config(hop1_kind, FSS_SIM_ROUND_TRIP, nm.shm_s1, nm.zkey_s1, nm.zrv, cfg_s1, sizeof(cfg_s1));
        sv1 = create_retry(&upt, hop1_kind, cfg_s1);
        if (!sv1) { fprintf(stderr, "[FAIL] principle: hop1 s1 create\n"); goto pdone; }
        if (!init_sim_ctrl) { fprintf(stderr, "[FAIL] principle: no init/fss/sim/ctrl\n"); goto pdone; }
        upt.set_sink(sv1, init_sim_ctrl);
    }

    if (hop1_kind == K_ZENOH && hop2_kind == K_ZENOH)      msleep(3000);
    else if (hop1_kind == K_ZENOH || hop2_kind == K_ZENOH) msleep(3000);
    else if (cross1 || cross2)                             msleep(300);

    /* Arm the upward readiness wave: tell every co-hosted node it is wired
     * (SIM_BOUND).  Cross-hop children wired+armed their own nodes already; the
     * sink (device) was armed during wiring above.  Each node runs only once its
     * downstream peers report Elaborated, so the wave flows sink → source no
     * matter the order we arm in. */
    if (ctrl_sim) local_sim(ctrl_sim, SIM_BOUND);
    local_sim(init_sim, SIM_BOUND);

    /* Wait for the head (initiator) to announce Elaborated — the whole wave has
     * completed and the federation is running (every transport matched).  THIS,
     * not a data-plane probe, is the start barrier. */
    if (!wait_for_flag(&fed.ready, 30000))
        fprintf(stderr, "[WARN] federation did not report ready within timeout\n");

    /* Stopwatch: bracket the delivery window from federation-running.  Sim-time
     * and wall-clock are decoupled — this only measures how long the transport
     * takes to move N frames end-to-end (see header). */
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    {
        int delivered;
        if (!cross1 && !cross2) {
            wait_for_count(&dev_count, frames, 10000);
            delivered = dev_count;
        } else {
            delivered = all_children_ok(kids, nkids) ? frames : -1;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (delivered >= frames) {
            double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9
                      + (double)(t1.tv_nsec - t0.tv_nsec);
            double ns_per_txn = ns / (double)frames;
            double txns_per_sec = ns > 0.0 ? (double)frames * 1e9 / ns : 0.0;
            printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
            printf("PLATFORM CAN PERF: frames=%d ns_per_txn=%.1f txns_per_sec=%.0f\n",
                   frames, ns_per_txn, txns_per_sec);
            rc = 0;
        } else {
            fprintf(stderr, "[FAIL] delivered=%d/%d\n", delivered, frames);
        }
    }

    local_sim(init_sim, SIM_STOPPED);
    if (ctrl_sim) local_sim(ctrl_sim, SIM_STOPPED);
    if (dev_sim) local_sim(dev_sim, SIM_STOPPED);

pdone:
    if (rc != 0) all_children_ok(kids, nkids);
    /* Teardown order (see run_device_child for the two opposite constraints):
     * INBOUND tb (ctrl→init, sinks into init/fss/time) must die BEFORE the nodes
     * are freed (reader UAF); OUTBOUND ta (init→ctrl, the init clock sends through
     * it) must OUTLIVE init's clock thread, which close(init_node) joins — so
     * destroy ta AFTER the closes.  The sim servers sv1 (ctrl→init) and sv2
     * (dev→ctrl) are INBOUND (their readers sink into init/ctrl), so they die with
     * the inbound group.  inbound → close nodes → outbound → data/host. */
    if (tb) upt.destroy(tb);
    if (sv1) upt.destroy(sv1);
    if (sv2 && have_down) down.destroy(sv2);
    if (cfgsv && have_down) down.destroy(cfgsv);
    if (init_node && tu) tu->close(tu->self, init_node);
    if (ctrl_node && tu) tu->close(tu->self, ctrl_node);
    if (dev_node  && td) td->close(td->self, dev_node);
    if (ta) upt.destroy(ta);
    if (tu) up.destroy(tu);
    if (have_down && td) down.destroy(td);
    (void)upt_loaded;
    return rc;
}
