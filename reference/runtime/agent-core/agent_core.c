/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * agent_core.c — the generic agent (see agent_core.h).  NON-NORMATIVE.
 *
 * Construction of every node goes through the model-loader vtable (the one
 * per-language seam); everything else — control interpretation, per-edge
 * channel attach on shm/zenoh, the readiness wave, teardown ordering — is
 * shared and knows nothing of any language.
 *
 * The agent runs two ways from the SAME core:
 *   - REMOTE (fss_agent_run): born with a home control channel, it blocks
 *     reading instructions off shm, then arms/waits/tears down and exits (its
 *     exit code is the delivery verdict when it hosts the counting sink).
 *   - IN-PROC (fss_agent_open/ctrl/arm/…): the orchestrator hosts it in its own
 *     process and feeds instructions by direct call, so a co-located node runs
 *     through exactly the same core — no privileged direct-hosted path.
 * Both share agent_open_transports / agent_do_instr / agent_arm / agent_stop /
 * agent_teardown below.
 */
#include "fss/runtime/agent_core.h"
#include "fss/runtime/orchestrator.h"        /* shared plumbing + taps */
#include "fss/runtime/control_protocol.h"
#include "fss/runtime/placement.h"           /* fss_place_resolve */
#include "fss/protocols/control_plan.h" /* FSS_CONTROL_PLAN_ID/META (R5) */
#include "fss/c/meta.h"                       /* fss_meta_find (PlanJson/Status offsets) */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fss_node_t *fss_reg_find(fss_reg_entry *reg, int n, const char *name)
{
    for (int i = 0; i < n; i++) if (!strcmp(reg[i].name, name)) return reg[i].node;
    return NULL;
}

/* The agent's whole state.  Data-edge transports are loaded LAZILY: an
 * OP_SERVER/OP_CLIENT names a transport (control::Transport, e.g. "shm"/"zenoh"),
 * the agent dlopens libfss_<name>.<ext> from its transport dir on first use,
 * confirms the plugin via fss_transport_name(), and caches it.
 * It holds NO topology map: it executes whatever instructions arrive. */
#define MAX_CH 8
#define MAX_XPORTS 8
#define MAX_FANOUT 8   /* peers a single one-way source endpoint can fan out to */
typedef struct { char name[32]; fss_chan_lib lib; int loaded; } fss_xport;

/* A data-plane FAN-OUT record: one local SOURCE endpoint feeding N peer sends
 * (the agent-core analogue of inproc.cpp's inproc_fanout).  The 1st peer on a
 * source is wired directly (the identity fast path, unchanged); a 2nd peer turns
 * the source into a shim (agent_fanout_send) that delivers to every peer in turn.
 * A peer is a (send, ctx) pair: for an OP_CLIENT source it is a cross channel's
 * INITIATOR send (shm can't share a segment, so each fan-out target is its OWN
 * shm channel — the SENDER shims across them); for an OP_BIND source it is the
 * target's receive, or the frame-count oracle when the target edge is counted. */
typedef struct {
    fss_endpoint_t *src;                    /* the local source endpoint being shimmed */
    fss_carrier_fn  peer_send[MAX_FANOUT];
    void           *peer_ctx[MAX_FANOUT];
    int             n;
} fss_fanout;
struct fss_agent {
    const fss_model_loader_t *loader;     /* the per-language model seam */
    const char      *xport_dir;           /* dir to resolve libfss_<name>.<ext> data plugins in */
    const char      *model_dir;           /* dir to resolve lib<name>.<ext> MODEL plugins in (by name) */
    fss_xport        xports[MAX_XPORTS]; int nxport;  /* lazily-loaded data-edge transport plugins */
    int              zen_settled;         /* one-shot 1s settle before the first zenoh client bind */
    const char      *zrole, *zrv;         /* this process's zenoh rendezvous role + endpoint */
    fss_transport_t *ctl;                 /* TOPOLOGY control channel (remote only; NULL when in-proc) */
    fss_chan_lib    *ctl_lib;             /* the control transport's lib (a registry entry; NULL when in-proc) */
    fss_endpoint_t   control_ep;          /* R11: control INITIATOR send endpoint (the agent PULLS its plan) */
    fss_transport_t *lc;                  /* SIM-CONTROL lifecycle channel (remote only): receives stop */
    fss_endpoint_t   lc_ep;               /* lifecycle TARGET sink (sets A->stop on a stop push) */
    int              frames;              /* completion bound */
    fss_reg_entry    reg[FSS_MAX_NODES]; int nreg;
    fss_transport_t *inbound[MAX_CH];  fss_chan_lib *in_lib[MAX_CH];  int n_inbound;   /* servers: destroy BEFORE close(node) */
    fss_transport_t *outbound[MAX_CH]; fss_chan_lib *out_lib[MAX_CH]; int n_outbound;  /* clients: destroy AFTER close(node) */
    fss_counting_ctx cs[MAX_CH];          /* frame-count oracles (one per counted data sink) */
    fss_endpoint_t   count_sink[MAX_CH];  /* persistent sink endpoints wrapping each counted data ep */
    int              n_counted;           /* number of FLAG_COUNT sinks in THIS agent (fan-out: >1) */
    fss_fanout       fanout[MAX_CH]; int n_fanout;  /* one-way source fan-out shims (data-plane) */
    volatile int     count;               /* total frames across ALL counted sinks in this agent */
    volatile int     counting;            /* set once a FLAG_COUNT sink is installed: this agent hosts dev */
    volatile int     done;
    volatile int     stop;                /* OP_STOP arrived (non-counting agent teardown trigger) */
    char             cfg_json[64];        /* run config; each process configures its own nodes LOCALLY */
};

/* Resolve a data-edge transport by NAME (control::Transport), loading its plugin
 * lazily on first use.  The plugin file is libfss_<name>.<ext> in the agent's
 * transport dir; the loaded plugin is confirmed by matching fss_transport_name()
 * against the requested name (transport_abi.h).  Returns the cached channel lib,
 * or NULL on any failure (unknown name, missing file, name mismatch). */
static fss_chan_lib *agent_transport(struct fss_agent *A, const char *name)
{
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < A->nxport; i++)
        if (!strcmp(A->xports[i].name, name)) return A->xports[i].loaded ? &A->xports[i].lib : NULL;
    if (A->nxport >= MAX_XPORTS) return NULL;
    fss_xport *x = &A->xports[A->nxport];
    snprintf(x->name, sizeof(x->name), "%s", name);
    if (fss_load_channel_named(A->xport_dir, name, &x->lib)) return NULL;
    x->loaded = 1; A->nxport++;
    return &x->lib;
}

/* Does a "node/ep" locator name the standard fss/config control port?  A config
 * edge's TARGET is served by the config RESPONDER (fan-in: N pullers -> 1
 * responder), not by the model's own config-set sink — see OP_SERVER/OP_BIND. */
static int is_config_loc(const char *loc)
{
    const char *s = loc ? strstr(loc, "fss/config") : NULL;
    return s && s[10] == '\0';   /* the endpoint tail is exactly "fss/config" */
}

/* Resolve "node/ep" against the agent's registry via the placement facility.
 * Endpoint resolution goes through fss_place_endpoint for a cdylib node. */
static fss_endpoint_t *agent_resolve(struct fss_agent *A, const char *node_ep)
{
    char buf[128]; snprintf(buf, sizeof(buf), "%s", node_ep);
    char *slash = strchr(buf, '/');
    if (!slash) return NULL;
    *slash = '\0';
    fss_node_t *n = fss_reg_find(A->reg, A->nreg, buf);
    if (!n) return NULL;
    return A->loader->get_endpoint(A->loader->self, n, slash + 1);
}

/* Data-plane fan-out shim: deliver the carrier to every peer of a one-way source
 * in turn (mirrors inproc.cpp's inproc_fanout).  One-way only, so there is no
 * write-back to ferry; the per-peer status is aggregated as OK unless a peer
 * errors (remember the last non-OK). */
static int agent_fanout_send(void *ctx, fss_carrier_t *c)
{
    fss_fanout *f = (fss_fanout *)ctx;
    int agg = FSS_SEND_OK;
    for (int i = 0; i < f->n; i++) {
        int rc = f->peer_send[i] ? f->peer_send[i](f->peer_ctx[i], c) : FSS_SEND_NO_RECEIVER;
        if (rc != FSS_SEND_OK) agg = rc;
    }
    return agg;
}

/* Wire an outbound peer (send, ctx) onto a local SOURCE endpoint, fanning out
 * when a source feeds more than one target (1 source -> N targets on a one-way
 * channel).  1st peer: the identity fast path (src->send = the peer directly —
 * behaviour is byte-identical to the single-target path).  2nd peer: migrate the
 * existing wiring and the new peer into a fanout record and install the shim.
 * 3rd+: append to the record.  `prev_*` is the wiring present on src BEFORE this
 * edge (NULL if none) — an OP_CLIENT attach overwrites src->send, so the caller
 * captures it before attach and passes it here. */
static void agent_fanout_add(struct fss_agent *A, fss_endpoint_t *src,
                             fss_carrier_fn prev_send, void *prev_ctx,
                             fss_carrier_fn new_send, void *new_ctx)
{
    for (int i = 0; i < A->n_fanout; i++) {   /* already fanning out on this source? append */
        if (A->fanout[i].src == src && A->fanout[i].n < MAX_FANOUT) {
            fss_fanout *f = &A->fanout[i];
            f->peer_send[f->n] = new_send; f->peer_ctx[f->n] = new_ctx; f->n++;
            src->send = agent_fanout_send; src->send_ctx = f;
            return;
        }
    }
    if (prev_send && A->n_fanout < MAX_CH) {   /* 2nd peer on this source: start fanning out */
        fss_fanout *f = &A->fanout[A->n_fanout++];
        f->src = src; f->n = 0;
        f->peer_send[f->n] = prev_send; f->peer_ctx[f->n] = prev_ctx; f->n++;
        f->peer_send[f->n] = new_send;  f->peer_ctx[f->n]  = new_ctx;  f->n++;
        src->send = agent_fanout_send; src->send_ctx = f;
        return;
    }
    src->send = new_send; src->send_ctx = new_ctx;   /* 1st peer: identity fast path */
}

/* Interpret ONE control instruction against the agent's state.  Each op mutates
 * agent_state and writes in->status (0 = ok); shared by the remote reader thread
 * (ctrl_interpret) and the in-proc driver (fss_agent_ctrl). */
static int agent_do_instr(struct fss_agent *A, fss_ctrl_instr *in)
{
    in->status = 0;
    switch (in->op) {
    case FSS_OP_PING:
        break;
    case FSS_OP_CONSTRUCT: {   /* bring the node to life through the model loader */
        if (A->nreg >= FSS_MAX_NODES) { in->status = 1; break; }
        /* arg1 is a model NAME: resolve it to a plugin file against the model dir
         * (name -> plugin, never a path — the same discipline as transports). */
        char mpath[512];
        fss_model_plugin_path(A->model_dir, in->arg1, mpath, sizeof(mpath));
        fss_node_t *n = A->loader->construct(A->loader->self, in->arg0, mpath);
        if (!n) { in->status = 1; break; }
        A->reg[A->nreg].name = strdup(in->arg0);
        A->reg[A->nreg].node = n; A->nreg++;
        break;
    }
    case FSS_OP_SERVER: {   /* inbound channel: channel(arg1) owner, attach TARGET -> arg0 */
        fss_chan_lib *lib = agent_transport(A, in->transport);
        int zenoh = !strcmp(in->transport, "zenoh");
        if (!lib) { in->status = 4; break; }
        fss_endpoint_t *ep = agent_resolve(A, in->arg0);
        if (!ep || A->n_inbound >= MAX_CH) { in->status = 1; break; }
        /* Config fan-in TARGET: init serves the run config to the pullers over this
         * round-trip channel.  Install the RESPONDER on init's fss/config sink
         * (self = cfg_json) so the channel's reader thread answers each puller's GET
         * in place.  fss_config_responder is stateless/reentrant (reads the request,
         * writes the reply from cfg_json, no shared mutable state), so the N shm
         * reader threads — one per per-edge round-trip segment — share it with NO
         * lock (mirror of the proven shm fan-in spike).  init's own model config
         * receive is unused (it PULLS its config via fss/config.send), so replacing
         * receive/self here is safe. */
        if (is_config_loc(in->arg0)) { ep->receive = fss_config_responder; ep->self = A->cfg_json; }
        char cfg[256];
        fss_chan_session_cfg(zenoh, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = fss_chan_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        fss_channel_t *ch = fss_chan_open_retry(t, in->arg1, in->roundtrip, 0 /*attach: orchestrator provisioned it (R11)*/);
        if (!ch) { in->status = 2; break; }
        if ((in->flags & FSS_CFLAG_COUNT) && A->n_counted < MAX_CH) {   /* wrap the data sink with the frame oracle */
            int ix = A->n_counted++;
            A->cs[ix].inner = ep; A->cs[ix].count = (int *)&A->count;
            A->count_sink[ix].self = &A->cs[ix]; A->count_sink[ix].receive = fss_counting_receive;
            t->attach(t->self, ch, &A->count_sink[ix], FSS_ROLE_TARGET);
            A->counting = 1;
        } else {
            t->attach(t->self, ch, ep, FSS_ROLE_TARGET);
        }
        A->in_lib[A->n_inbound] = lib;
        A->inbound[A->n_inbound++] = t;
        break;
    }
    case FSS_OP_CLIENT: {   /* outbound channel: channel(arg1) attacher, attach INITIATOR arg0 */
        fss_chan_lib *lib = agent_transport(A, in->transport);
        int zenoh = !strcmp(in->transport, "zenoh");
        if (!lib) { in->status = 4; break; }
        fss_endpoint_t *ep = agent_resolve(A, in->arg0);
        if (!ep) { if (in->flags & FSS_CFLAG_OPTIONAL) break;   /* absent optional ep (e.g. no config pull) */
                   in->status = 1; break; }
        if (A->n_outbound >= MAX_CH) { in->status = 1; break; }
        char cfg[256];
        fss_chan_session_cfg(zenoh, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = fss_chan_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        if (zenoh && !A->zen_settled) { fss_msleep(1000); A->zen_settled = 1; }   /* let the session rendezvous */
        fss_channel_t *ch = fss_chan_open_retry(t, in->arg1, in->roundtrip, 0 /*attacher*/);
        if (!ch) { in->status = 2; break; }
        /* Capture any wiring already on this source BEFORE attach overwrites
         * ep->send: a 2nd+ OP_CLIENT on the same source is a fan-out (1->N on a
         * one-way channel, e.g. shm's N independent segments) — the attach installs
         * THIS channel's INITIATOR send, and agent_fanout_add shims the source
         * across all peers' sends.  The 1-target case is the identity fast path. */
        fss_carrier_fn prev_send = ep->send; void *prev_ctx = ep->send_ctx;
        if (t->attach(t->self, ch, ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK) { in->status = 3; break; }
        agent_fanout_add(A, ep, prev_send, prev_ctx, ep->send, ep->send_ctx);
        A->out_lib[A->n_outbound] = lib;
        A->outbound[A->n_outbound++] = t;
        break;
    }
    case FSS_OP_BIND: {   /* in-process edge inside the agent: arg0/.send -> arg1/.receive */
        fss_endpoint_t *from = agent_resolve(A, in->arg0);
        fss_endpoint_t *to   = agent_resolve(A, in->arg1);
        if (!from || !to) { in->status = 1; break; }
        /* The new peer is either the frame-count oracle (counted edge) or the
         * target's receive (direct identity wire).  agent_fanout_add installs it,
         * fanning `from` out when the same source feeds >1 target (1->N one-way —
         * e.g. an in-proc CAN broadcast to two devices in one agent). */
        fss_carrier_fn new_send; void *new_ctx;
        if (is_config_loc(in->arg1)) {  /* in-proc config fan-in: bind the puller's
             * send straight to init's config RESPONDER (self = cfg_json), the same
             * server the cross-process OP_SERVER installs.  An inproc config edge
             * unions the puller and init into one group, so this is a direct
             * same-process round-trip call; N pullers binding the one responder IS
             * the in-proc N->1 fan-in (no shim: distinct sources, one sink fn). */
            new_send = fss_config_responder; new_ctx = A->cfg_json;
        } else if ((in->flags & FSS_CFLAG_COUNT) && A->n_counted < MAX_CH) {   /* tap the data edge with the frame oracle */
            int ix = A->n_counted++;
            A->cs[ix].inner = to; A->cs[ix].count = (int *)&A->count;
            new_send = fss_counting_receive; new_ctx = &A->cs[ix];
            A->counting = 1;
        } else {                        /* direct identity wire: send = peer->receive */
            new_send = to->receive; new_ctx = to->self;
        }
        agent_fanout_add(A, from, from->send, from->send_ctx, new_send, new_ctx);
        break;
    }
    case FSS_OP_STOP:
        A->stop = 1;
        break;
    case FSS_OP_DONE:
        A->done = 1;
        break;
    default:
        in->status = 255u;
    }
    return FSS_SEND_OK;   /* round-trip: shm ships `in` (with status) back */
}

/* The remote control sink (runs on the shm control reader thread).  Dispatches by
 * carrier id: a control::plan carrier (R5) carries the agent's WHOLE build+wire
 * plan as a JSON PlanJson slot — read it and run every step in one go; a
 * control::instr carrier is a single lifecycle op (ARM/STOP/…). */
static int ctrl_interpret(void *self, fss_carrier_t *c)
{
    struct fss_agent *A = (struct fss_agent *)self;
    if (!c || !c->data_ptr) return FSS_SEND_NO_RECEIVER;

    if (c->id == FSS_CONTROL_PLAN_ID) {
        uint32_t pj_off, pj_size;
        if (!c->meta_ptr ||
            !fss_meta_find(c->meta_ptr, c->meta_size, "control::PlanJson", &pj_off, &pj_size) ||
            (size_t)pj_off + pj_size > c->data_size) return FSS_SEND_NO_RECEIVER;
        int rc = fss_agent_run_plan(A, (const char *)c->data_ptr + pj_off);
        uint32_t st_off, st_size;   /* write control::Status back over the round-trip */
        if (fss_meta_find(c->meta_ptr, c->meta_size, "control::Status", &st_off, &st_size)
            && st_size >= sizeof(uint32_t) && (size_t)st_off + st_size <= c->data_size) {
            uint32_t s = (uint32_t)rc; memcpy((uint8_t *)c->data_ptr + st_off, &s, sizeof(s));
        }
        return rc;
    }

    if (c->data_size < sizeof(fss_ctrl_instr)) return FSS_SEND_NO_RECEIVER;
    return agent_do_instr(A, (fss_ctrl_instr *)c->data_ptr);
}

/* ── shared lifecycle pieces (used by both the remote and in-proc entries) ──── */

/* Stash the transport-plugin search dir (data-edge transports load lazily by
 * name, see agent_transport) and the zenoh rendezvous facts, build the run
 * config.  The inproc_plugin arg is accepted but unused (kept for launcher
 * compatibility — the launcher still passes --inproc, and we just ignore it). */
static int agent_open_transports(struct fss_agent *A, const fss_model_loader_t *loader,
                                 const char *inproc_plugin, const char *xport_dir,
                                 const char *model_dir,
                                 const char *zrole, const char *zrv,
                                 int frames, int period_us)
{
    (void)inproc_plugin;   /* no longer used: construction is via the placement facility */
    memset(A, 0, sizeof(*A));
    A->loader = loader; A->xport_dir = xport_dir; A->model_dir = model_dir;
    A->zrole = zrole; A->zrv = zrv; A->frames = frames;
    fss_build_config_json(frames, period_us, A->cfg_json, sizeof(A->cfg_json));
    return 0;
}

/* Configure each hosted node locally, then arm sink-first (last-constructed
 * first — the orchestrator constructs the sink dev before ctrl).  Each process
 * configures ITS OWN nodes: the run JSON is identical everywhere (born-with
 * frames/period), so a node's config pull is served by a local responder and no
 * config channel crosses the process boundary.  Optional: absent on rust/fmi
 * controllers. */
static void agent_arm(struct fss_agent *A)
{
    for (int i = 0; i < A->nreg; i++) {
        fss_endpoint_t *cfg_ep = A->loader->get_endpoint(A->loader->self, A->reg[i].node, "fss/config");
        /* Install the LOCAL config responder ONLY if nothing already wired this
         * node's config send.  A PULLER (config fan-in) already had its fss/config
         * send set to the cross-process channel INITIATOR by OP_CLIENT — or, in the
         * all-inproc cell, bound to init's responder by OP_BIND — so do NOT clobber
         * it, else the node would answer ITSELF locally instead of pulling from init.
         * A node with no config edge (the single-device path / the 576) has a NULL
         * config send here and gets the local responder exactly as before. */
        if (cfg_ep && !cfg_ep->send) { cfg_ep->send = fss_config_responder; cfg_ep->send_ctx = A->cfg_json; }
    }
    for (int i = A->nreg - 1; i >= 0; i--)
        fss_local_sim(A->loader->get_endpoint(A->loader->self, A->reg[i].node, "fss/sim"), FSS_SIM_BOUND);
}

/* A counting agent (hosts dev) waits for the frames to land; a non-counting
 * agent (e.g. a lone ctrl in the shm/shm split) has no local frame count and
 * waits for the stop push on its SIM-CONTROL lifecycle channel (sets A->stop).
 * Returns 1 on a clean completion. */
static int agent_wait_delivery(struct fss_agent *A)
{
    /* Fan-out in ONE agent (e.g. in-proc broadcast to 2 devices): each counted
     * sink contributes A->frames to the shared count, so the bound scales with
     * how many counted sinks this agent hosts (1 in the single-device path). */
    if (A->counting) return fss_wait_for_count(&A->count, A->frames * A->n_counted, 15000);
    for (int w = 0; w < 30000 && !A->stop; w += 5) fss_msleep(5);
    return A->stop ? 1 : 0;
}

/* Fire SIM_STOPPED into every hosted node, then a short settle before teardown. */
static void agent_stop(struct fss_agent *A)
{
    for (int i = 0; i < A->nreg; i++)
        fss_local_sim(A->loader->get_endpoint(A->loader->self, A->reg[i].node, "fss/sim"), FSS_SIM_STOPPED);
    fss_msleep(200);
}

/* Teardown: inbound (readers sink INTO our nodes) BEFORE destroy; outbound (our
 * clock sends THROUGH them, destroy joins the clock) AFTER destroy; then the
 * control channel.  The loader's destroy calls fss_place_destroy which
 * fss_destroy's and dlcloses the artefact DLL. */
static void agent_teardown(struct fss_agent *A)
{
    for (int i = 0; i < A->n_inbound; i++)  A->in_lib[i]->destroy(A->inbound[i]);
    for (int i = 0; i < A->nreg; i++)       A->loader->destroy(A->loader->self, A->reg[i].node);
    for (int i = 0; i < A->n_outbound; i++) A->out_lib[i]->destroy(A->outbound[i]);
    if (A->lc  && A->ctl_lib) A->ctl_lib->destroy(A->lc);    /* lifecycle channel */
    if (A->ctl && A->ctl_lib) A->ctl_lib->destroy(A->ctl);   /* topology channel */
}

/* ── JSON plan (R5) ───────────────────────────────────────────────────────────
 * The control carrier is a JSON PLAN document: an ordered array of step objects
 * `[{"op":N,"a0":..,"a1":..,"a2":..,"xport":..,"rt":N,"fl":N}, ...]` in sink-first
 * order (the orchestrator builds it; fss_build_plan_step appends).  An agent PULLS
 * its whole plan once and runs every step through the existing agent_do_instr —
 * the JSON is only the transport format; the executor is unchanged.  These are
 * fixed-schema scanners (not a general JSON parser): our step values are ints and
 * quoted strings with no nested objects, so the first '}' ends a step object. */

/* Object-scoped int field in [obj,end): "key": <int>.  Returns def if absent. */
static long fss_json_int(const char *obj, const char *end, const char *key, long def)
{
    char pat[24]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(obj, pat);
    if (!p || p >= end) return def;
    p = strchr(p + strlen(pat), ':'); if (!p || p >= end) return def;
    p++; while (*p == ' ' || *p == '\t') p++;
    return strtol(p, NULL, 10);
}
/* Object-scoped string field in [obj,end): "key": "value".  Empty if absent. */
static void fss_json_str(const char *obj, const char *end, const char *key, char *out, size_t n)
{
    if (n) out[0] = '\0';
    char pat[24]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(obj, pat);
    if (!p || p >= end) return;
    p = strchr(p + strlen(pat), ':'); if (!p || p >= end) return;
    p++; while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && p < end && i + 1 < n) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
}

/* Run every step of a JSON plan through agent_do_instr, in order.  Returns 0 on
 * success, or the first failing step's status.  (Whatever steps the plan holds:
 * construct+wire[+DONE] for a remote agent; construct+wire only for the in-proc
 * p0 agent, whose arm the orchestrator drives after installing the root latch.) */
int fss_agent_run_plan(struct fss_agent *A, const char *plan_json)
{
    if (!plan_json) return 1;
    const char *p = plan_json;
    while ((p = strchr(p, '{')) != NULL) {
        const char *end = strchr(p, '}');
        if (!end) break;
        fss_ctrl_instr in; memset(&in, 0, sizeof(in));
        in.op        = (uint32_t)fss_json_int(p, end, "op", FSS_OP_PING);
        in.roundtrip = (uint32_t)fss_json_int(p, end, "rt", 0);
        in.flags     = (uint32_t)fss_json_int(p, end, "fl", 0);
        fss_json_str(p, end, "a0",    in.arg0,      sizeof(in.arg0));
        fss_json_str(p, end, "a1",    in.arg1,      sizeof(in.arg1));
        fss_json_str(p, end, "a2",    in.arg2,      sizeof(in.arg2));
        fss_json_str(p, end, "xport", in.transport, sizeof(in.transport));
        agent_do_instr(A, &in);
        if (in.status != 0) return (int)in.status;
        p = end + 1;
    }
    return 0;
}

/* Minimal breadcrumb reader: find "key" then copy the following "..."-quoted
 * string value into out.  NOT a general JSON parser — the breadcrumb is a flat
 * string->string map the orchestrator writes ({"transport":..,"control":..}). */
static int fss_bc_get(const char *json, const char *key, char *out, size_t n)
{
    if (!json || !out || n == 0) return 0;
    char pat[64]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':'); if (!p) return 0;
    p++; while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return 0;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return (*p == '"') ? 1 : 0;
}

/* Standard breadcrumb bootstrap: bring up the control transport the agent phones
 * home over, create its channel, and wire the agent's control sink.  This is the
 * in-proc dual of the launcher's --fss-parent flag; a dlopen'd model calls it
 * after reading its native config.  The breadcrumb is a flat JSON map:
 *   {"transport":"<name>","control":"<control channel name>"}
 * `transport` is a NAME (fss_transport_name(), e.g. "shm"), resolved to a plugin
 * through the SAME agent_transport() path a data edge uses (transport dir +
 * fss_transport_name() confirmation + cache), NOT a plugin path.  `control` is
 * the arbitrary channel name (an opaque token) the agent OWNS (round-trip: it
 * pulls its instructions and the orchestrator attaches as the initiator). */
/* Lifecycle (sim-control) sink: a stop push from the orchestrator on the SEPARATE
 * lifecycle channel sets the agent's stop flag.  That channel only ever carries
 * stop, so any arrival means "tear down".  Kept OFF the topology channel. */
static int lifecycle_stop_receive(void *self, fss_carrier_t *c)
{
    (void)c; ((struct fss_agent *)self)->stop = 1; return FSS_SEND_OK;
}

/* PULL this agent's whole build+wire plan from the orchestrator (R11): send an
 * empty control::plan request on the topology channel (INITIATOR); the
 * orchestrator's responder fills PlanJson in the round-trip reply; run every
 * step (construct + attach — all channels are provisioned, so any order works). */
static int agent_pull_plan(struct fss_agent *A)
{
    uint32_t pj_off, pj_size, st_off, st_size;
    if (!fss_meta_find(FSS_CONTROL_PLAN_META, FSS_CONTROL_PLAN_META_LEN,
                       "control::PlanJson", &pj_off, &pj_size)) return 1;
    size_t need = (size_t)pj_off + pj_size;
    if (fss_meta_find(FSS_CONTROL_PLAN_META, FSS_CONTROL_PLAN_META_LEN,
                      "control::Status", &st_off, &st_size)
        && (size_t)st_off + st_size > need) need = (size_t)st_off + st_size;
    uint8_t buf[4096];
    if (need > sizeof(buf) || !A->control_ep.send) return 1;
    memset(buf, 0, need);
    fss_carrier_t c; memset(&c, 0, sizeof(c));
    c.id = FSS_CONTROL_PLAN_ID; c.data_ptr = buf; c.data_size = need;
    c.meta_ptr = (void *)FSS_CONTROL_PLAN_META; c.meta_size = FSS_CONTROL_PLAN_META_LEN;
    if (A->control_ep.send(A->control_ep.send_ctx, &c) != FSS_SEND_OK) return 1;  /* reply carries PlanJson */
    return fss_agent_run_plan(A, (const char *)buf + pj_off);
}

int fss_topology_transport_init(struct fss_agent *A, const char *breadcrumb_json)
{
    char name[32], ctl_name[64], lc_name[64];
    if (!fss_bc_get(breadcrumb_json, "transport", name, sizeof(name)) ||
        !fss_bc_get(breadcrumb_json, "control",   ctl_name, sizeof(ctl_name)) ||
        !fss_bc_get(breadcrumb_json, "lifecycle", lc_name, sizeof(lc_name))) {
        fprintf(stderr, "[FAIL] agent: bad breadcrumb: %s\n",
                breadcrumb_json ? breadcrumb_json : "(null)");
        return 1;
    }
    A->ctl_lib = agent_transport(A, name);
    if (!A->ctl_lib) { fprintf(stderr, "[FAIL] agent: control transport %s\n", name); return 1; }

    /* TOPOLOGY channel: the orchestrator OWNS it; the agent attaches as INITIATOR
     * and PULLS its plan through control_ep.send (round-trip). */
    A->ctl = fss_chan_create_retry(A->ctl_lib, "");
    if (!A->ctl) { fprintf(stderr, "[FAIL] agent: control create\n"); return 1; }
    fss_channel_t *cch = fss_chan_open_retry(A->ctl, ctl_name, 1 /*round-trip*/, 0 /*attacher*/);
    if (!cch) { fprintf(stderr, "[FAIL] agent: control channel %s\n", ctl_name); return 1; }
    memset(&A->control_ep, 0, sizeof(A->control_ep));
    if (A->ctl->attach(A->ctl->self, cch, &A->control_ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK
        || !A->control_ep.send) {
        fprintf(stderr, "[FAIL] agent: control attach %s\n", ctl_name); return 1; }

    /* SIM-CONTROL lifecycle channel (separate plane): attach TARGET; a stop push
     * from the orchestrator sets A->stop. */
    A->lc = fss_chan_create_retry(A->ctl_lib, "");
    if (!A->lc) { fprintf(stderr, "[FAIL] agent: lifecycle create\n"); return 1; }
    fss_channel_t *lch = fss_chan_open_retry(A->lc, lc_name, 0 /*one-way*/, 0 /*attacher*/);
    if (!lch) { fprintf(stderr, "[FAIL] agent: lifecycle channel %s\n", lc_name); return 1; }
    memset(&A->lc_ep, 0, sizeof(A->lc_ep));
    A->lc_ep.self = A; A->lc_ep.receive = lifecycle_stop_receive;
    A->lc->attach(A->lc->self, lch, &A->lc_ep, FSS_ROLE_TARGET);
    return 0;
}

/* ── the REMOTE agent (born with a home control channel) ─────────────────────
 * Loads its transports, creates a control endpoint on the shm back-channel to
 * home, executes the instructions that arrive, then arms + runs + waits + tears
 * down.  Exit code is the delivery verdict when it hosts the counting sink. */
int fss_agent_run(const fss_model_loader_t *loader,
                  const char *inproc_plugin, const char *xport_dir,
                  const char *model_dir,
                  const char *zrole, const char *zrv,
                  const char *breadcrumb, int frames, int period_us)
{
    struct fss_agent A;
    if (agent_open_transports(&A, loader, inproc_plugin, xport_dir, model_dir,
                              zrole, zrv, frames, period_us)) return 1;

    if (fss_topology_transport_init(&A, breadcrumb)) return 1;

    /* R11: PULL the whole build+wire plan (call-back), run it, then arm. */
    if (agent_pull_plan(&A)) { fprintf(stderr, "[FAIL] agent: pull/run plan\n"); return 1; }

    agent_arm(&A);
    int ok = agent_wait_delivery(&A);
    agent_stop(&A);
    agent_teardown(&A);
    if (!ok) fprintf(stderr, "[FAIL] agent: count=%d/%d\n", A.count, frames);
    return ok ? 0 : 1;
}

/* ── the IN-PROC agent (the orchestrator's own process-0 agent) ──────────────
 * No home control channel: the orchestrator drives it by direct fss_agent_ctrl
 * calls.  Same core, same arming/teardown; the orchestrator (not the agent)
 * waits for the whole federation, so the lifecycle is stepped rather than a
 * single blocking run. */
fss_agent_t *fss_agent_open(const fss_model_loader_t *loader,
                            const char *inproc_plugin, const char *xport_dir,
                            const char *model_dir,
                            const char *zrole, const char *zrv,
                            int frames, int period_us)
{
    struct fss_agent *A = (struct fss_agent *)malloc(sizeof(*A));
    if (!A) return NULL;
    if (agent_open_transports(A, loader, inproc_plugin, xport_dir, model_dir,
                              zrole, zrv, frames, period_us)) { free(A); return NULL; }
    return A;
}

int fss_agent_ctrl(fss_agent_t *A, fss_ctrl_instr *in) { return agent_do_instr(A, in); }

fss_endpoint_t *fss_agent_endpoint(fss_agent_t *A, const char *node, const char *ep)
{
    char buf[128]; snprintf(buf, sizeof(buf), "%s/%s", node, ep);
    return agent_resolve(A, buf);
}

void fss_agent_arm(fss_agent_t *A)            { agent_arm(A); }
int  fss_agent_is_counting(fss_agent_t *A)    { return A->counting; }
int  fss_agent_wait_delivery(fss_agent_t *A)  { return agent_wait_delivery(A); }

void fss_agent_stop_and_close(fss_agent_t *A)
{
    agent_stop(A);
    agent_teardown(A);
    free(A);
}
