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
typedef struct { char name[32]; fss_chan_lib lib; int loaded; } fss_xport;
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
    fss_counting_ctx cs;                  /* the frame-count oracle (one data sink) */
    fss_endpoint_t   count_sink;          /* persistent sink endpoint wrapping the data ep */
    volatile int     count;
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
        char cfg[256];
        fss_chan_session_cfg(zenoh, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = fss_chan_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        fss_channel_t *ch = fss_chan_open_retry(t, in->arg1, in->roundtrip, 0 /*attach: orchestrator provisioned it (R11)*/);
        if (!ch) { in->status = 2; break; }
        if (in->flags & FSS_CFLAG_COUNT) {   /* wrap the data sink with the frame oracle */
            A->cs.inner = ep; A->cs.count = (int *)&A->count;
            A->count_sink.self = &A->cs; A->count_sink.receive = fss_counting_receive;
            t->attach(t->self, ch, &A->count_sink, FSS_ROLE_TARGET);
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
        if (t->attach(t->self, ch, ep, FSS_ROLE_INITIATOR) != FSS_SEND_OK) { in->status = 3; break; }
        A->out_lib[A->n_outbound] = lib;
        A->outbound[A->n_outbound++] = t;
        break;
    }
    case FSS_OP_BIND: {   /* in-process edge inside the agent: arg0/.send -> arg1/.receive */
        fss_endpoint_t *from = agent_resolve(A, in->arg0);
        fss_endpoint_t *to   = agent_resolve(A, in->arg1);
        if (!from || !to) { in->status = 1; break; }
        if (in->flags & FSS_CFLAG_COUNT) {   /* tap the data edge with the frame oracle */
            A->cs.inner = to; A->cs.count = (int *)&A->count;
            from->send = fss_counting_receive; from->send_ctx = &A->cs;
            A->counting = 1;
        } else {                        /* direct identity wire: send = peer->receive */
            from->send     = to->receive;
            from->send_ctx = to->self;
        }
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
        if (cfg_ep) { cfg_ep->send = fss_config_responder; cfg_ep->send_ctx = A->cfg_json; }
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
    if (A->counting) return fss_wait_for_count(&A->count, A->frames, 15000);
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
