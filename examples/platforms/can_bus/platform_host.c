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
 * MEASUREMENT.  A "transaction" = one can::frame delivered end-to-end.  The rate
 * is taken AT THE SINK: the device's counting shim stamps the wall-clock of the
 * 1st and the Nth frame received and reports (t_last - t_first)/(N-1) as
 *   PLATFORM CAN PERF: frames=F ns_per_txn=N txns_per_sec=T
 * The process that hosts the sink prints this BEFORE teardown, so the fixed
 * shutdown cost (grace sleep + transport destroy + process exit, ~250ms) is never
 * inside the window — the old bracket-around-children-exit folded it in and could
 * not be measured cleanly at any N.  The parent prints the PASS oracle separately.
 * Simulation time and wall-clock are decoupled; wall-clock is only the stopwatch.
 * The steady-state rate is time-sync-bound (paced models advance in windowed
 * quanta), not the raw transport hand-off rate.
 *
 * CLI:  --hop1 <kind>:<plugin> --hop2 <kind>:<plugin>
 *       --initiator <p> --controller <p> --device <p> [--frames N]
 *   (kind ∈ inproc|shm|zenoh)
 */
#include "fss/transport_abi.h"
#include "fss/runtime/placement.h"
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

/* Session config a transport is create()d with.  create-vs-attach (owner) and
 * round-trip-vs-one-way are now channel() parameters, not a config dialect; the
 * only create() input left is the SESSION config — empty for shm/inproc, the
 * process rendezvous (role + endpoint) for zenoh's shared session.  The channel
 * NAME + shape then go to t->channel(). */
static void session_config(int kind, const char *zrv, char *out, size_t n)
{
    if (kind == K_ZENOH && g_zrole && zrv) snprintf(out, n, "%s=%s", g_zrole, zrv);
    else if (n)                           out[0] = '\0';
}

static fss_transport_t *create_retry(transport_lib *lib, int kind, const char *cfg)
{
    if (kind == K_INPROC) return lib->create(cfg);
    int tries = (kind == K_SHM) ? 400 : 40;
    fss_transport_t *t = NULL;
    for (int i = 0; i < tries && !t; i++) { t = lib->create(cfg); if (!t) msleep(5); }
    return t;
}

/* Open a named channel on a transport, retrying for an attacher (owner = 0)
 * until the owner has provisioned the medium; a single try for an owner. */
static fss_channel_t *channel_open_retry(fss_transport_t *t, const char *name,
                                         int roundtrip, int owner)
{
    if (!t || !t->channel) return NULL;
    fss_channel_t *ch = t->channel(t->self, name, roundtrip, owner, NULL, 0);
    if (ch || owner) return ch;
    for (int i = 0; i < 400 && !ch; i++) { msleep(5); ch = t->channel(t->self, name, roundtrip, owner, NULL, 0); }
    return ch;
}

/* The two channel-creation primitives every cross-process hop repeats.  A SERVER
 * channel creates a transport, OWNS the named channel, and installs its inbound
 * sink (attach TARGET); a CLIENT channel creates a transport, attaches to the
 * named channel, and installs a local endpoint's send (attach INITIATOR).  Both
 * return NULL on any failure; the caller prints its own per-channel diagnostic
 * and tears down.  These fold the time/sim/config channels only — the data
 * channels (tlm/can) stay hand-written because they interleave the frame oracle
 * and the zenoh settle delay.  For shm the channel name is the segment name; for
 * zenoh it is the key. */
static fss_transport_t *make_server_channel(transport_lib *lib, int kind, int roundtrip,
                                            const char *shm, const char *zkey, const char *zrv,
                                            fss_endpoint_t *sink)
{
    char cfg[256];
    session_config(kind, zrv, cfg, sizeof(cfg));
    fss_transport_t *t = create_retry(lib, kind, cfg);
    if (!t) return NULL;
    const char *name = (kind == K_SHM) ? shm : zkey;
    fss_channel_t *ch = channel_open_retry(t, name, roundtrip, 1 /*owner*/);
    if (!ch) { lib->destroy(t); return NULL; }
    t->attach(t->self, ch, sink, FSS_ROLE_TARGET);
    return t;
}
/* Binds local->send on the named channel.  A NULL local (an endpoint the node did
 * not expose) is a failure, matching the hand-written `!ep ||` guards it folds. */
static fss_transport_t *make_client_channel(transport_lib *lib, int kind, int roundtrip,
                                            const char *shm, const char *zkey, const char *zrv,
                                            fss_endpoint_t *local, const char *ep)
{
    if (!local) return NULL;
    char cfg[256];
    session_config(kind, zrv, cfg, sizeof(cfg));
    fss_transport_t *t = create_retry(lib, kind, cfg);
    if (!t) return NULL;
    (void)ep;   /* endpoint selection is per-channel now, not a bind locator */
    const char *name = (kind == K_SHM) ? shm : zkey;
    fss_channel_t *ch = channel_open_retry(t, name, roundtrip, 0 /*attacher*/);
    if (!ch) { lib->destroy(t); return NULL; }
    if (t->attach(t->self, ch, local, FSS_ROLE_INITIATOR) != FSS_SEND_OK) return NULL;
    return t;
}

/* A delivery-counting sink shim.  When `target` > 0 it also brackets the
 * STEADY-STATE delivery window at the sink: the wall-clock of the 1st and the
 * Nth frame received.  Reporting (t_last - t_first)/(target-1) excludes BOTH
 * federation bring-up and teardown — the fixed ~250ms shutdown (grace sleep +
 * transport destroy + process exit) is never inside the measured window — so a
 * cross-process ns/txn is the true per-transaction cost, not a teardown-
 * dominated artefact (which is why the old bracket-around-child-exit could not
 * be measured cleanly).  A sink has ONE receiving thread, so the count has a
 * single writer; stamps are written before the count is published, so a waiter
 * that observes `target` is guaranteed to see the final stamp. */
typedef struct {
    fss_endpoint_t *inner;
    volatile int   *count;
    int             target;            /* frames to measure; 0 => count only */
    struct timespec t_first, t_last;   /* sink steady-state bracket */
} counting_ctx;
static int counting_receive(void *self, fss_carrier_t *c)
{
    counting_ctx *cs = (counting_ctx *)self;
    int rc = (cs->inner && cs->inner->receive)
                 ? cs->inner->receive(cs->inner->self, c) : FSS_SEND_NO_RECEIVER;
    if (rc == FSS_SEND_OK) {
        if (cs->target > 0) {
            struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
            int n = *cs->count;                  /* single writer: this thread */
            if (n == 0)              cs->t_first = now;
            if (n + 1 == cs->target) cs->t_last  = now;
        }
        (*cs->count)++;
    }
    return rc;
}

/* Print the sink's steady-state PERF line.  Called by whichever process hosts
 * the true sink (device can_rx), BEFORE any teardown, and fflush'd because the
 * children _exit() (which does not flush stdio).  The parent prints the PASS
 * oracle separately; the perf number is intentionally decoupled from it. */
static void print_perf(const counting_ctx *cs)
{
    if (!cs || cs->target < 2) return;
    double ns = (double)(cs->t_last.tv_sec  - cs->t_first.tv_sec) * 1e9
              + (double)(cs->t_last.tv_nsec - cs->t_first.tv_nsec);
    int    spans = cs->target - 1;             /* inter-arrival intervals */
    double ns_per_txn   = ns / (double)spans;
    double txns_per_sec = ns > 0.0 ? (double)spans * 1e9 / ns : 0.0;
    printf("PLATFORM CAN PERF: frames=%d ns_per_txn=%.1f txns_per_sec=%.0f\n",
           cs->target, ns_per_txn, txns_per_sec);
    fflush(stdout);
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

/* Completion-wait budget for N frames to arrive end-to-end.  The steady-state
 * delivery rate is time-sync-bound (paced models advance in windowed quanta, so
 * cross-process throughput is tens-to-hundreds of frames/s, not the raw
 * transport rate), so the wait MUST scale with N or a large-N run gives up
 * mid-stream and tears down early — which is what made high-N runs look like
 * failures/hangs.  The base covers federation bring-up jitter.  This is a
 * generous ceiling, not the measurement; the PERF number is the sink's own
 * first→last bracket.  (The federation-READY barrier stays a fixed 30s.) */
static int completion_ms(int frames) { return 10000 + 15 * frames; }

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
    session_config(hop2_kind, nm->zrv, cfg, sizeof(cfg));
    fss_transport_t *t_data = create_retry(&lib, hop2_kind, cfg);
    if (!t_data) { fprintf(stderr, "[FAIL] dev child: data create(%s)\n", cfg); _exit(1); }
    const char *data_name = (hop2_kind == K_SHM) ? nm->shm_d2 : nm->zkey_d2;
    fss_channel_t *data_ch = channel_open_retry(t_data, data_name, FSS_CAN_ROUND_TRIP, 1 /*owner*/);
    if (!data_ch) { fprintf(stderr, "[FAIL] dev child: data channel %s\n", data_name); _exit(1); }

    fss_node_t *dev = fss_place_construct("dev", device);
    if (!dev) { fprintf(stderr, "[FAIL] dev child: open\n"); _exit(1); }
    fss_endpoint_t *can_rx   = fss_place_endpoint(dev, "can_rx");
    fss_endpoint_t *dev_time = fss_place_endpoint(dev, "fss/time");
    fss_endpoint_t *sim      = fss_place_endpoint(dev, "fss/sim");
    fss_endpoint_t *dev_cfg  = fss_place_endpoint(dev, "fss/config");
    if (!can_rx || !dev_time) { fprintf(stderr, "[FAIL] dev child: endpoints\n"); _exit(1); }

    /* data sink: count frames into the device's can_rx.  This is the true
     * federation SINK — measure the steady-state delivery window here. */
    volatile int count = 0;
    counting_ctx cs; memset(&cs, 0, sizeof(cs));
    cs.inner = can_rx; cs.count = &count; cs.target = frames;
    fss_endpoint_t sink; memset(&sink, 0, sizeof(sink));
    sink.self = &cs; sink.receive = counting_receive;
    t_data->attach(t_data->self, data_ch, &sink, FSS_ROLE_TARGET);

    /* TIME inbound: a one-way server; sink = dev/fss/time directly (windows only —
     * sim-status rides its OWN channel now, never the time link). */
    fss_transport_t *t_time_in = make_server_channel(&lib, hop2_kind, FSS_TIME_ROUND_TRIP,
                                    nm->shm_t2a, nm->zkey_t2a, nm->zrv, dev_time);
    if (!t_time_in) { fprintf(stderr, "[FAIL] dev child: time-in create\n"); _exit(1); }

    /* TIME outbound: a one-way client; bind dev/fss/time.send → ctrl's time
     * server (so the device's window origination reaches the controller).  The
     * window is fire-and-forget (time-sync spec): one-way, no reply ring. */
    fss_transport_t *t_time_out = make_client_channel(&lib, hop2_kind, FSS_TIME_ROUND_TRIP,
                                     nm->shm_t2b, nm->zkey_t2b, nm->zrv, dev_time, "fss/time");
    if (!t_time_out) { fprintf(stderr, "[FAIL] dev child: bind dev/fss/time\n"); _exit(1); }

    /* SIM outbound (dev->ctrl, UP): a round-trip (delivery-confirmed) client on its
     * OWN channel.  Bind dev/fss/sim.send → ctrl/fss/sim/dev (the controller's
     * downstream sink for this device), so the device's Elaborated is never lost. */
    fss_transport_t *t_sim_out = make_client_channel(&lib, hop2_kind, FSS_SIM_ROUND_TRIP,
                                    nm->shm_s2, nm->zkey_s2, nm->zrv, sim, "fss/sim/dev");
    if (!t_sim_out) { fprintf(stderr, "[FAIL] dev child: bind dev/fss/sim\n"); _exit(1); }

    /* CONFIG pull (fan-in): a hop2 ROUND-TRIP client whose send is bound to the
     * orchestrator's single config responder (the server lives on the controller's
     * host — the parent for inproc_shm, the ctrl child for shm_shm).  The device's
     * binding issues a config::param_request{Get} on dev/fss/config at SIM_BOUND and
     * applies the in-place reply — the wire form of the in-proc pull, replacing the
     * old child-side push.  Created LAST (after this child's own servers are up) so
     * the cross-process create order cannot deadlock: the host's t2a client attaches
     * our time server before we block attaching its config server.  `frames` below
     * is the child's OWN completion-wait bound (inherited via fork — not node config). */
    fss_transport_t *t_cfg = make_client_channel(&lib, hop2_kind, FSS_CONFIG_ROUND_TRIP,
                                 nm->shm_cfg2, nm->zkey_cfg2, nm->zrv, dev_cfg, "fss/config");
    if (!t_cfg) { fprintf(stderr, "[FAIL] dev child: bind dev/fss/config\n"); _exit(1); }

    /* Sink: no downstream peers, so on "wired" it runs at once and announces
     * Elaborated UP to the controller on its dedicated fss/sim channel — the foot
     * of the readiness wave. */
    local_sim(sim, SIM_BOUND);
    int ok = wait_for_count(&count, frames, completion_ms(frames));
    /* Report the steady-state delivery rate BEFORE teardown (the sink is here). */
    if (ok) print_perf(&cs);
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
    fss_place_destroy(dev);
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
    session_config(hop1_kind, nm->zrv, cfg1, sizeof(cfg1));
    fss_transport_t *t1 = create_retry(&l1, hop1_kind, cfg1);
    if (!t1) { fprintf(stderr, "[FAIL] ctrl child: data create(%s)\n", cfg1); _exit(1); }
    const char *d1_name = (hop1_kind == K_SHM) ? nm->shm_d1 : nm->zkey_d1;
    fss_channel_t *d1_ch = channel_open_retry(t1, d1_name, FSS_TLM_ROUND_TRIP, 1 /*owner*/);
    if (!d1_ch) { fprintf(stderr, "[FAIL] ctrl child: data channel %s\n", d1_name); _exit(1); }

    fss_node_t *ctrl = fss_place_construct("ctrl", controller);
    if (!ctrl) { fprintf(stderr, "[FAIL] ctrl child: open ctrl\n"); _exit(1); }
    fss_endpoint_t *tx        = fss_place_endpoint(ctrl, "tx");
    fss_endpoint_t *can_tx    = fss_place_endpoint(ctrl, "can_tx");
    fss_endpoint_t *ctrl_t0   = fss_place_endpoint(ctrl, "fss/time");      /* init peer */
    fss_endpoint_t *ctrl_t1   = fss_place_endpoint(ctrl, "fss/time/dev");  /* dev peer */
    fss_endpoint_t *ctrl_sim  = fss_place_endpoint(ctrl, "fss/sim");          /* UP report */
    fss_endpoint_t *ctrl_sim_dev = fss_place_endpoint(ctrl, "fss/sim/dev");   /* dev's Elaborated sink */
    fss_endpoint_t *ctrl_cfg  = fss_place_endpoint(ctrl, "fss/config");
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
    t1->attach(t1->self, d1_ch, &sink, FSS_ROLE_TARGET);

    /* hop1 TIME inbound: server, sink = ctrl/fss/time (init -> ctrl windows).
     * init->ctrl TIME link: windows only → ctrl/fss/time (sim-status is on its own
     * channel now, never the time link). */
    fss_transport_t *t1a = make_server_channel(&l1, hop1_kind, FSS_TIME_ROUND_TRIP,
                              nm->shm_t1a, nm->zkey_t1a, nm->zrv, ctrl_t0);
    if (!t1a) { fprintf(stderr, "[FAIL] ctrl child: t1a create\n"); _exit(1); }

    /* hop1 TIME outbound: client, bind ctrl/fss/time.send -> init (ctrl->init). */
    fss_transport_t *t1b = make_client_channel(&l1, hop1_kind, FSS_TIME_ROUND_TRIP,
                              nm->shm_t1b, nm->zkey_t1b, nm->zrv, ctrl_t0, "fss/time");
    if (!t1b) { fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/time\n"); _exit(1); }

    /* hop1 SIM outbound (ctrl->init, UP): round-trip (delivery-confirmed) client on
     * its OWN channel; bind ctrl/fss/sim.send → init/fss/sim/ctrl. */
    fss_transport_t *s1 = make_client_channel(&l1, hop1_kind, FSS_SIM_ROUND_TRIP,
                             nm->shm_s1, nm->zkey_s1, nm->zrv, ctrl_sim, "fss/sim/ctrl");
    if (!s1) { fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/sim\n"); _exit(1); }

    /* hop2 downstream */
    transport_lib l2; fss_transport_t *t2 = NULL;       /* data */
    transport_lib l2t; fss_transport_t *t2a = NULL, *t2b = NULL, *s2sv = NULL; /* time in/out + sim in */
    fss_transport_t *cfgsv_c = NULL;             /* hop2 config responder server (shm_shm) */
    fss_endpoint_t cfg_sink_c; memset(&cfg_sink_c, 0, sizeof(cfg_sink_c));
    int l2t_loaded = 0;
    /* When hop2 is inproc the device is co-hosted HERE, so this process owns the
     * true sink and measures the steady-state delivery window. */
    volatile int dev_count2 = 0;
    counting_ctx dev_cs2; memset(&dev_cs2, 0, sizeof(dev_cs2));
    int have_dev_sink = 0;
    if (hop2_kind == K_INPROC) {
        if (load_transport(hop2_plugin, &l2)) _exit(1);
        t2 = l2.create(NULL);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: inproc create\n"); _exit(1); }
        fss_node_t *dev = fss_place_construct("dev", device);
        if (!dev) { fprintf(stderr, "[FAIL] ctrl child: open dev\n"); _exit(1); }
        fss_endpoint_t *dev_can_rx = fss_place_endpoint(dev, "can_rx");
        fss_endpoint_t *dev_time   = fss_place_endpoint(dev, "fss/time");
        fss_endpoint_t *dev_sim    = fss_place_endpoint(dev, "fss/sim");
        if (!dev_can_rx || !dev_time) { fprintf(stderr, "[FAIL] ctrl child: dev eps\n"); _exit(1); }
        /* device co-hosted here: it PULLs config from this child's local responder
         * (the same in-proc fan-in install the parent uses for its co-hosted nodes). */
        wire_local_config(fss_place_endpoint(dev, "fss/config"), cfg_json_c);
        /* inproc bind: can_tx.send -> dev/can_rx.receive.  Route through the
         * counting sink so this process (host of the device) measures the
         * steady-state delivery window. */
        { fss_endpoint_t *peer = fss_place_resolve("dev/can_rx");
          if (!peer) { fprintf(stderr, "[FAIL] ctrl child: bind can_tx -> dev/can_rx\n"); _exit(1); }
          dev_cs2.inner = peer; dev_cs2.count = &dev_count2; dev_cs2.target = frames;
          can_tx->send = counting_receive; can_tx->send_ctx = &dev_cs2;
          have_dev_sink = 1; }
        /* inproc fss/time both directions, windows only.  ctrl→dev via placement.
         * dev→ctrl: wire the identity send=peer->receive by hand. */
        { fss_endpoint_t *peer = fss_place_resolve("dev/fss/time");
          if (!peer) { fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/time/dev -> dev\n"); _exit(1); }
          ctrl_t1->send = peer->receive; ctrl_t1->send_ctx = peer->self; }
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
        session_config(hop2_kind, nm->zrv, cfg2, sizeof(cfg2));
        t2 = create_retry(&l2, hop2_kind, cfg2);
        if (!t2) { fprintf(stderr, "[FAIL] ctrl child: hop2 data client\n"); _exit(1); }
        if (hop2_kind == K_ZENOH) msleep(1000);
        const char *d2_name = (hop2_kind == K_SHM) ? nm->shm_d2 : nm->zkey_d2;
        fss_channel_t *d2_ch = channel_open_retry(t2, d2_name, FSS_CAN_ROUND_TRIP, 0 /*attacher*/);
        if (!d2_ch) { fprintf(stderr, "[FAIL] ctrl child: hop2 data channel %s\n", d2_name); _exit(1); }
        if (t2->attach(t2->self, d2_ch, can_tx, FSS_ROLE_INITIATOR) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] ctrl child: attach can_tx -> %s\n", d2_name); _exit(1);
        }

        l2t = l2; l2t_loaded = 1;  /* same plugin, reuse fns */
        /* TIME inbound (dev->ctrl): server, sink = ctrl/fss/time/dev (windows only,
         * sim on its own). */
        t2b = make_server_channel(&l2t, hop2_kind, FSS_TIME_ROUND_TRIP,
                  nm->shm_t2b, nm->zkey_t2b, nm->zrv, ctrl_t1);
        if (!t2b) { fprintf(stderr, "[FAIL] ctrl child: t2b create\n"); _exit(1); }
        /* TIME outbound (ctrl->dev): client, bind ctrl/fss/time/dev.send -> dev. */
        t2a = make_client_channel(&l2t, hop2_kind, FSS_TIME_ROUND_TRIP,
                  nm->shm_t2a, nm->zkey_t2a, nm->zrv, ctrl_t1, "fss/time");
        if (!t2a) { fprintf(stderr, "[FAIL] ctrl child: bind ctrl/fss/time/dev\n"); _exit(1); }
        /* hop2 SIM inbound (dev->ctrl, UP): round-trip server on its OWN channel;
         * sink = ctrl/fss/sim/dev (this controller's downstream sink for the
         * device's Elaborated). */
        if (!ctrl_sim_dev) { fprintf(stderr, "[FAIL] ctrl child: no fss/sim/dev\n"); _exit(1); }
        s2sv = make_server_channel(&l2t, hop2_kind, FSS_SIM_ROUND_TRIP,
                   nm->shm_s2, nm->zkey_s2, nm->zrv, ctrl_sim_dev);
        if (!s2sv) { fprintf(stderr, "[FAIL] ctrl child: s2 create\n"); _exit(1); }
        /* hop2 CONFIG (dev pull): round-trip server, sink = the config responder
         * seeded with the run JSON.  The device child binds its fss/config.send here
         * and pulls at wiring — this child is the device's hop2 config source. */
        cfg_sink_c.self = cfg_json_c; cfg_sink_c.receive = config_responder;
        cfgsv_c = make_server_channel(&l2t, hop2_kind, FSS_CONFIG_ROUND_TRIP,
                      nm->shm_cfg2, nm->zkey_cfg2, nm->zrv, &cfg_sink_c);
        if (!cfgsv_c) { fprintf(stderr, "[FAIL] ctrl child: config create\n"); _exit(1); }
    }

    /* Relay: "wired" arms it, but it runs only once its downstream (the device)
     * reports Elaborated on ctrl/fss/sim/dev; it then announces Elaborated UP to the
     * initiator on its own fss/sim channel (sink at the parent = init/fss/sim/ctrl). */
    local_sim(ctrl_sim, SIM_BOUND);
    int ok = wait_for_count(&count, frames, completion_ms(frames));
    /* If the device is co-hosted here (hop2 inproc), this process is the sink:
     * wait for the last frame to land and report the steady-state rate. */
    if (have_dev_sink) { wait_for_count(&dev_count2, frames, completion_ms(frames)); print_perf(&dev_cs2); }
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
    fss_place_destroy(ctrl);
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
        session_config(hop1_kind, nm.zrv, cfg1, sizeof(cfg1));
        tu = create_retry(&up, hop1_kind, cfg1);
    }
    if (!tu) { fprintf(stderr, "[FAIL] principle: hop1 data create\n"); goto pdone; }

    {
        init_node = fss_place_construct("init", initiator);
    }
    if (!init_node) { fprintf(stderr, "[FAIL] principle: open initiator\n"); goto pdone; }

    fss_endpoint_t *init_socket = fss_place_endpoint(init_node, "socket");
    fss_endpoint_t *init_time   = fss_place_endpoint(init_node, "fss/time");
    init_sim = fss_place_endpoint(init_node, "fss/sim");
    init_sim_ctrl = fss_place_endpoint(init_node, "fss/sim/ctrl");  /* ctrl's Elaborated sink */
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
    wire_local_config(fss_place_endpoint(init_node, "fss/config"), cfg_json);

    if (!cross1) {
        /* hop1 inproc: co-host controller. */
        ctrl_node = fss_place_construct("ctrl", controller);
        if (!ctrl_node) { fprintf(stderr, "[FAIL] principle: open controller\n"); goto pdone; }
        fss_endpoint_t *can_tx  = fss_place_endpoint(ctrl_node, "can_tx");
        fss_endpoint_t *ctrl_t0 = fss_place_endpoint(ctrl_node, "fss/time");
        fss_endpoint_t *ctrl_t1 = fss_place_endpoint(ctrl_node, "fss/time/dev");
        ctrl_sim = fss_place_endpoint(ctrl_node, "fss/sim");
        ctrl_sim_dev = fss_place_endpoint(ctrl_node, "fss/sim/dev");  /* dev's Elaborated sink */
        if (!can_tx || !ctrl_t0 || !ctrl_t1) { fprintf(stderr, "[FAIL] principle: ctrl eps\n"); goto pdone; }
        wire_local_config(fss_place_endpoint(ctrl_node, "fss/config"), cfg_json);

        if (!cross2) {
            /* device co-hosted inproc. */
            if (load_transport(hop2_plugin, &down)) goto pdone;
            have_down = 1;
            td = down.create(NULL);
            if (!td) { fprintf(stderr, "[FAIL] principle: hop2 inproc create\n"); goto pdone; }
            dev_node = fss_place_construct("dev", device);
            if (!dev_node) { fprintf(stderr, "[FAIL] principle: open device\n"); goto pdone; }
            fss_endpoint_t *dev_can_rx = fss_place_endpoint(dev_node, "can_rx");
            fss_endpoint_t *dev_time   = fss_place_endpoint(dev_node, "fss/time");
            dev_sim = fss_place_endpoint(dev_node, "fss/sim");
            if (!dev_can_rx || !dev_time) { fprintf(stderr, "[FAIL] principle: dev eps\n"); goto pdone; }
            wire_local_config(fss_place_endpoint(dev_node, "fss/config"), cfg_json);
            dev_cs.inner = dev_can_rx; dev_cs.count = &dev_count; dev_cs.target = frames;
            can_tx->send = counting_receive; can_tx->send_ctx = &dev_cs;
            /* hop2 inproc fss/time both ways (windows only).  Direct wire via placement. */
            { fss_endpoint_t *peer = fss_place_resolve("dev/fss/time");
              if (!peer) { fprintf(stderr, "[FAIL] principle: bind inproc hop2 fss/time\n"); goto pdone; }
              ctrl_t1->send = peer->receive; ctrl_t1->send_ctx = peer->self; }
            { fss_endpoint_t *peer = fss_place_resolve("ctrl/fss/time/dev");
              if (!peer) { fprintf(stderr, "[FAIL] principle: bind inproc hop2 dev->ctrl time\n"); goto pdone; }
              dev_time->send = peer->receive; dev_time->send_ctx = peer->self; }
            /* inproc SIM dev->ctrl (UP), separate channel. */
            if (!ctrl_sim_dev) { fprintf(stderr, "[FAIL] principle: no ctrl/fss/sim/dev\n"); goto pdone; }
            { fss_endpoint_t *peer = fss_place_resolve("ctrl/fss/sim/dev");
              if (!peer) { fprintf(stderr, "[FAIL] principle: bind dev/fss/sim -> ctrl/fss/sim/dev\n"); goto pdone; }
              dev_sim->send = peer->receive; dev_sim->send_ctx = peer->self; }
            /* Sink: "wired" runs the device now; it announces Elaborated UP to the
             * controller on the dedicated fss/sim link — the foot of the wave. */
            local_sim(dev_sim, SIM_BOUND);
        } else {
            /* device across hop2 (its child): data one-way + two time channels. */
            if (load_transport(hop2_plugin, &down)) goto pdone;
            have_down = 1;
            char cfg2[256];
            session_config(hop2_kind, nm.zrv, cfg2, sizeof(cfg2));
            td = create_retry(&down, hop2_kind, cfg2);
            if (!td) { fprintf(stderr, "[FAIL] principle: hop2 data client\n"); goto pdone; }
            if (hop2_kind == K_ZENOH) msleep(1000);
            const char *d2n = (hop2_kind == K_SHM) ? nm.shm_d2 : nm.zkey_d2;
            fss_channel_t *d2c = channel_open_retry(td, d2n, FSS_CAN_ROUND_TRIP, 0 /*attacher*/);
            if (!d2c) { fprintf(stderr, "[FAIL] principle: hop2 data channel %s\n", d2n); goto pdone; }
            if (td->attach(td->self, d2c, can_tx, FSS_ROLE_INITIATOR) != FSS_SEND_OK) {
                fprintf(stderr, "[FAIL] principle: attach can_tx -> %s\n", d2n); goto pdone;
            }
            /* TIME inbound (dev->ctrl): server, sink = ctrl/fss/time/dev (ctrl
             * co-hosted here; windows only → ctrl/fss/time/dev). */
            fss_transport_t *t2b = make_server_channel(&down, hop2_kind, FSS_TIME_ROUND_TRIP,
                                       nm.shm_t2b, nm.zkey_t2b, nm.zrv, ctrl_t1);
            if (!t2b) { fprintf(stderr, "[FAIL] principle: hop2 t2b create\n"); goto pdone; }
            /* TIME outbound (ctrl->dev): client, bind ctrl/fss/time/dev.send -> dev. */
            fss_transport_t *t2a = make_client_channel(&down, hop2_kind, FSS_TIME_ROUND_TRIP,
                                       nm.shm_t2a, nm.zkey_t2a, nm.zrv, ctrl_t1, "fss/time");
            if (!t2a) { fprintf(stderr, "[FAIL] principle: bind ctrl/fss/time/dev\n"); goto pdone; }
            /* hop2 SIM inbound (dev->ctrl, UP): round-trip server, sink = ctrl/fss/sim/dev. */
            if (!ctrl_sim_dev) { fprintf(stderr, "[FAIL] principle: no ctrl/fss/sim/dev\n"); goto pdone; }
            sv2 = make_server_channel(&down, hop2_kind, FSS_SIM_ROUND_TRIP,
                      nm.shm_s2, nm.zkey_s2, nm.zrv, ctrl_sim_dev);
            if (!sv2) { fprintf(stderr, "[FAIL] principle: hop2 s2 create\n"); goto pdone; }
            /* hop2 CONFIG (dev pull): round-trip server, sink = the single config
             * responder (fan-in target) seeded with the run JSON.  The device child
             * binds its fss/config.send here; its binding pulls at wiring. */
            cfg_sink2.self = cfg_json; cfg_sink2.receive = config_responder;
            cfgsv = make_server_channel(&down, hop2_kind, FSS_CONFIG_ROUND_TRIP,
                        nm.shm_cfg2, nm.zkey_cfg2, nm.zrv, &cfg_sink2);
            if (!cfgsv) { fprintf(stderr, "[FAIL] principle: hop2 config create\n"); goto pdone; }
        }

        /* hop1 data bind (init/socket -> ctrl/tx). */
        { fss_endpoint_t *peer = fss_place_resolve("ctrl/tx");
          if (!peer) { fprintf(stderr, "[FAIL] principle: bind init/socket -> ctrl/tx\n"); goto pdone; }
          init_socket->send = peer->receive; init_socket->send_ctx = peer->self; }
        /* hop1 inproc fss/time both ways (windows only — both nodes on placement registry). */
        { fss_endpoint_t *p1 = fss_place_resolve("ctrl/fss/time");
          fss_endpoint_t *p2 = fss_place_resolve("init/fss/time");
          if (!p1 || !p2) { fprintf(stderr, "[FAIL] principle: bind inproc hop1 fss/time\n"); goto pdone; }
          init_time->send = p1->receive; init_time->send_ctx = p1->self;
          ctrl_t0->send   = p2->receive; ctrl_t0->send_ctx   = p2->self; }
        /* inproc SIM ctrl->init (UP), separate channel. */
        if (!ctrl_sim || !init_sim_ctrl) {
            fprintf(stderr, "[FAIL] principle: bind ctrl/fss/sim -> init/fss/sim/ctrl\n"); goto pdone;
        }
        { fss_endpoint_t *peer = fss_place_resolve("init/fss/sim/ctrl");
          if (!peer) { fprintf(stderr, "[FAIL] principle: bind ctrl/fss/sim -> init/fss/sim/ctrl\n"); goto pdone; }
          ctrl_sim->send = peer->receive; ctrl_sim->send_ctx = peer->self; }
    } else {
        /* hop1 cross: controller in its child.  Bind init/socket -> remote tx. */
        if (hop1_kind == K_ZENOH) msleep(1000);
        const char *d1n = (hop1_kind == K_SHM) ? nm.shm_d1 : nm.zkey_d1;
        fss_channel_t *d1c = channel_open_retry(tu, d1n, FSS_TLM_ROUND_TRIP, 0 /*attacher*/);
        if (!d1c) { fprintf(stderr, "[FAIL] principle: hop1 data channel %s\n", d1n); goto pdone; }
        if (tu->attach(tu->self, d1c, init_socket, FSS_ROLE_INITIATOR) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] principle: attach init/socket -> %s\n", d1n); goto pdone;
        }
        /* hop1 TIME: inbound (ctrl->init) server, sink = init/fss/time;
         *            outbound (init->ctrl) client, bind init/fss/time.send -> ctrl. */
        if (load_transport(hop1_plugin, &upt)) goto pdone;
        upt_loaded = 1;
        /* ctrl->init TIME link: windows only → init/fss/time (sim on its own channel). */
        tb = make_server_channel(&upt, hop1_kind, FSS_TIME_ROUND_TRIP,
                 nm.shm_t1b, nm.zkey_t1b, nm.zrv, init_time);   /* ctrl->init sink */
        if (!tb) { fprintf(stderr, "[FAIL] principle: hop1 t1b create\n"); goto pdone; }
        ta = make_client_channel(&upt, hop1_kind, FSS_TIME_ROUND_TRIP,
                 nm.shm_t1a, nm.zkey_t1a, nm.zrv, init_time, "fss/time");   /* init->ctrl send */
        if (!ta) { fprintf(stderr, "[FAIL] principle: bind init/fss/time\n"); goto pdone; }
        /* hop1 SIM inbound (ctrl->init, UP): round-trip server on its OWN channel;
         * sink = init/fss/sim/ctrl (the source's downstream sink for the controller).
         * init reports the federation UP to the orchestrator on init/fss/sim's send. */
        if (!init_sim_ctrl) { fprintf(stderr, "[FAIL] principle: no init/fss/sim/ctrl\n"); goto pdone; }
        sv1 = make_server_channel(&upt, hop1_kind, FSS_SIM_ROUND_TRIP,
                  nm.shm_s1, nm.zkey_s1, nm.zrv, init_sim_ctrl);
        if (!sv1) { fprintf(stderr, "[FAIL] principle: hop1 s1 create\n"); goto pdone; }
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

    /* Completion + measurement.  The PERF number is taken at the SINK (steady-
     * state, see counting_receive/print_perf) by whichever process hosts the
     * device — never bracketed around teardown.  Here the parent only decides
     * DELIVERY (the PASS oracle): for all-inproc it owns the sink, so it waits on
     * dev_count and prints PERF itself; for a cross hop the sink is a child that
     * already printed PERF, and the parent confirms correctness via child exit. */
    {
        int delivered;
        if (!cross1 && !cross2) {
            wait_for_count(&dev_count, frames, completion_ms(frames));
            delivered = dev_count;
        } else {
            delivered = all_children_ok(kids, nkids) ? frames : -1;
        }
        if (delivered >= frames) {
            printf("PLATFORM CAN PASS: acked=%d/%d\n", frames, frames);
            if (!cross1 && !cross2) print_perf(&dev_cs);   /* sink is here */
            fflush(stdout);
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
    if (init_node) fss_place_destroy(init_node);
    if (ctrl_node) fss_place_destroy(ctrl_node);
    if (dev_node)  fss_place_destroy(dev_node);
    if (ta) upt.destroy(ta);
    if (tu) up.destroy(tu);
    if (have_down && td) down.destroy(td);
    (void)upt_loaded;
    return rc;
}
