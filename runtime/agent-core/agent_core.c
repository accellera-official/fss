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

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fss_node_t *fss_reg_find(fss_reg_entry *reg, int n, const char *name)
{
    for (int i = 0; i < n; i++) if (!strcmp(reg[i].name, name)) return reg[i].node;
    return NULL;
}

/* The agent's whole state.  It is born with only its construction transport
 * (inproc) and a directory to resolve data-edge transport plugins in; the
 * control back-channel comes from the breadcrumb.  Data-edge transports are
 * loaded LAZILY: an OP_SERVER/OP_CLIENT names a transport (control::Transport,
 * e.g. "shm"/"zenoh"), the agent dlopens libfss_<name>.<ext> from its transport
 * dir on first use, confirms the plugin via fss_transport_name(), and caches it.
 * It holds NO topology map: it executes whatever instructions arrive. */
#define MAX_CH 8
#define MAX_XPORTS 8
typedef struct { char name[32]; fss_chan_lib lib; int loaded; } fss_xport;
struct fss_agent {
    const fss_model_loader_t *loader;     /* the per-language model seam */
    fss_inproc_lib   ilib;                /* the inproc plugin (owned; freed at teardown) */
    fss_transport_t *inproc;              /* construction transport (construct-here) */
    const char      *xport_dir;           /* dir to resolve libfss_<name>.<ext> data plugins in */
    fss_xport        xports[MAX_XPORTS]; int nxport;  /* lazily-loaded data-edge transport plugins */
    int              zen_settled;         /* one-shot 1s settle before the first zenoh client bind */
    const char      *zrole, *zrv;         /* this process's zenoh rendezvous role + endpoint */
    fss_transport_t *ctl;                 /* home control channel (remote only; NULL when in-proc) */
    fss_chan_lib     ctl_lib; int have_ctl_lib; /* control transport plugin (from the breadcrumb) */
    fss_endpoint_t   control_ep;          /* persistent control sink (wraps ctrl_interpret) */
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
#ifndef FSS_MODULE_SUFFIX
#define FSS_MODULE_SUFFIX ".so"
#endif
    char path[512];
    if (A->xport_dir && A->xport_dir[0])
        snprintf(path, sizeof(path), "%s/libfss_%s%s", A->xport_dir, name, FSS_MODULE_SUFFIX);
    else
        snprintf(path, sizeof(path), "libfss_%s%s", name, FSS_MODULE_SUFFIX);   /* fall back to the loader search path */
    if (fss_load_channel(path, &x->lib)) return NULL;
    const char *(*rep)(void) = (const char *(*)(void))dlsym(x->lib.dl, "fss_transport_name");
    if (!rep || strcmp(rep(), name)) {
        fprintf(stderr, "[FAIL] agent: transport %s: name mismatch/absent (%s)\n",
                name, rep ? rep() : "(none)");
        return NULL;
    }
    x->loaded = 1; A->nxport++;
    return &x->lib;
}

/* Resolve "node/ep" against the agent's registry (node names have no '/'; the ep
 * name may, e.g. "fss/time").  Endpoint resolution goes through the model loader
 * (a cdylib delegates to the inproc transport; another language may not). */
static fss_endpoint_t *agent_resolve(struct fss_agent *A, const char *node_ep)
{
    char buf[128]; snprintf(buf, sizeof(buf), "%s", node_ep);
    char *slash = strchr(buf, '/');
    if (!slash) return NULL;
    *slash = '\0';
    fss_node_t *n = fss_reg_find(A->reg, A->nreg, buf);
    if (!n) return NULL;
    return A->loader->get_endpoint(A->loader->self, A->inproc, n, slash + 1);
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
        fss_node_t *n = A->loader->construct(A->loader->self, A->inproc, in->arg0, in->arg1);
        if (!n) { in->status = 1; break; }
        A->reg[A->nreg].name = strdup(in->arg0);
        A->reg[A->nreg].node = n; A->nreg++;
        break;
    }
    case FSS_OP_SERVER: {   /* inbound channel: create[-rr] arg1, set_sink -> arg0 */
        fss_chan_lib *lib = agent_transport(A, in->transport);
        int zenoh = !strcmp(in->transport, "zenoh");
        if (!lib) { in->status = 4; break; }
        fss_endpoint_t *ep = agent_resolve(A, in->arg0);
        if (!ep || A->n_inbound >= MAX_CH) { in->status = 1; break; }
        char cfg[256];
        fss_chan_server_cfg(zenoh, in->roundtrip, in->arg1, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = fss_chan_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        if (in->flags & FSS_CFLAG_COUNT) {   /* wrap the data sink with the frame oracle */
            A->cs.inner = ep; A->cs.count = (int *)&A->count;
            A->count_sink.self = &A->cs; A->count_sink.receive = fss_counting_receive;
            t->set_sink(t->self, &A->count_sink);
            A->counting = 1;
        } else {
            t->set_sink(t->self, ep);
        }
        A->in_lib[A->n_inbound] = lib;
        A->inbound[A->n_inbound++] = t;
        break;
    }
    case FSS_OP_CLIENT: {   /* outbound channel: attach[-rr] arg1, bind arg0 -> peer */
        fss_chan_lib *lib = agent_transport(A, in->transport);
        int zenoh = !strcmp(in->transport, "zenoh");
        if (!lib) { in->status = 4; break; }
        fss_endpoint_t *ep = agent_resolve(A, in->arg0);
        if (!ep) { if (in->flags & FSS_CFLAG_OPTIONAL) break;   /* absent optional ep (e.g. no config pull) */
                   in->status = 1; break; }
        if (A->n_outbound >= MAX_CH) { in->status = 1; break; }
        char cfg[256];
        fss_chan_client_cfg(zenoh, in->roundtrip, in->arg1, A->zrole, A->zrv, cfg, sizeof(cfg));
        fss_transport_t *t = fss_chan_create_retry(lib, cfg);
        if (!t) { in->status = 2; break; }
        if (zenoh && !A->zen_settled) { fss_msleep(1000); A->zen_settled = 1; }   /* let the session rendezvous */
        char loc[128]; fss_chan_bind_loc(zenoh, in->arg1, in->arg2, loc, sizeof(loc));
        if (t->bind(t->self, ep, loc) != FSS_SEND_OK) { in->status = 3; break; }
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
        } else {                        /* identity bind through the construction transport */
            if (A->inproc->bind(A->inproc->self, from, in->arg1) != FSS_SEND_OK) { in->status = 2; break; }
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

/* The remote control sink (runs on the shm control reader thread). */
static int ctrl_interpret(void *self, fss_carrier_t *c)
{
    struct fss_agent *A = (struct fss_agent *)self;
    if (!c || !c->data_ptr || c->data_size < sizeof(fss_ctrl_instr)) return FSS_SEND_NO_RECEIVER;
    return agent_do_instr(A, (fss_ctrl_instr *)c->data_ptr);
}

/* ── shared lifecycle pieces (used by both the remote and in-proc entries) ──── */

/* Load the construction transport the agent is always born with (inproc), stash
 * the transport-plugin search dir (data-edge transports load lazily by name, see
 * agent_transport) and the zenoh rendezvous facts, build the run config. */
static int agent_open_transports(struct fss_agent *A, const fss_model_loader_t *loader,
                                 const char *inproc_plugin, const char *xport_dir,
                                 const char *zrole, const char *zrv,
                                 int frames, int period_us)
{
    memset(A, 0, sizeof(*A));
    A->loader = loader; A->xport_dir = xport_dir;
    A->zrole = zrole; A->zrv = zrv; A->frames = frames;
    fss_build_config_json(frames, period_us, A->cfg_json, sizeof(A->cfg_json));

    if (fss_load_inproc(inproc_plugin, &A->ilib)) return 1;
    A->inproc = A->ilib.create(NULL);
    if (!A->inproc) { fprintf(stderr, "[FAIL] agent: inproc create\n"); return 1; }
    return 0;
}

/* Configure each hosted node locally, then arm sink-first (last-constructed
 * first — the orchestrator constructs the sink dev before ctrl).  Each process
 * configures ITS OWN nodes: the run JSON is identical everywhere (born-with
 * frames/period), so a node's config pull is served by a local responder and no
 * config channel crosses the process boundary (which would be a leaf-to-leaf
 * link a zenoh star cannot route).  Optional: absent on rust/fmi controllers. */
static void agent_arm(struct fss_agent *A)
{
    for (int i = 0; i < A->nreg; i++) {
        fss_endpoint_t *cfg_ep = A->loader->get_endpoint(A->loader->self, A->inproc, A->reg[i].node, "fss/config");
        if (cfg_ep) { cfg_ep->send = fss_config_responder; cfg_ep->send_ctx = A->cfg_json; }
    }
    for (int i = A->nreg - 1; i >= 0; i--)
        fss_local_sim(A->loader->get_endpoint(A->loader->self, A->inproc, A->reg[i].node, "fss/sim"), FSS_SIM_BOUND);
}

/* A counting agent (hosts dev) waits for the frames to land; a non-counting
 * agent (e.g. a lone ctrl in the shm/shm split) has no local frame count and
 * waits for the orchestrator's OP_STOP.  Returns 1 on a clean completion. */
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
        fss_local_sim(A->loader->get_endpoint(A->loader->self, A->inproc, A->reg[i].node, "fss/sim"), FSS_SIM_STOPPED);
    fss_msleep(200);
}

/* Teardown: inbound (readers sink INTO our nodes) BEFORE close; outbound (our
 * clock sends THROUGH them, close joins the clock) AFTER close; then the control
 * channel + the construction transport.  The construction transport is separate
 * from every channel, so all inbound channels must die before close frees the
 * endpoints.  The loader's destroy sits exactly at close(node). */
static void agent_teardown(struct fss_agent *A)
{
    for (int i = 0; i < A->n_inbound; i++)  A->in_lib[i]->destroy(A->inbound[i]);
    for (int i = 0; i < A->nreg; i++)       A->loader->destroy(A->loader->self, A->inproc, A->reg[i].node);
    for (int i = 0; i < A->n_outbound; i++) A->out_lib[i]->destroy(A->outbound[i]);
    if (A->ctl && A->have_ctl_lib) A->ctl_lib.destroy(A->ctl);
    A->ilib.destroy(A->inproc);
}

/* Minimal breadcrumb reader: find "key" then copy the following "..."-quoted
 * string value into out.  NOT a general JSON parser — the breadcrumb is a flat
 * string->string map the orchestrator writes ({"transport":..,"config":..}). */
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

/* Standard breadcrumb bootstrap: load the control transport plugin the agent was
 * born with, create its channel, and wire the agent's control sink.  This is the
 * in-proc dual of the launcher's --fss-parent flag; a dlopen'd model calls it
 * after reading its native config.  The breadcrumb is a flat JSON map:
 *   {"transport":"<plugin .so>","config":"<transport create() config>"}
 * The agent is medium-agnostic: it hands `config` straight to the plugin's
 * create() and never interprets it. */
int fss_topology_transport_init(struct fss_agent *A, const char *breadcrumb_json)
{
    char plugin[256], config[256];
    if (!fss_bc_get(breadcrumb_json, "transport", plugin, sizeof(plugin)) ||
        !fss_bc_get(breadcrumb_json, "config",    config, sizeof(config))) {
        fprintf(stderr, "[FAIL] agent: bad breadcrumb: %s\n",
                breadcrumb_json ? breadcrumb_json : "(null)");
        return 1;
    }
    if (fss_load_channel(plugin, &A->ctl_lib)) return 1;
    A->have_ctl_lib = 1;
    A->ctl = fss_chan_create_retry(&A->ctl_lib, config);
    if (!A->ctl) { fprintf(stderr, "[FAIL] agent: control create(%s)\n", config); return 1; }
    memset(&A->control_ep, 0, sizeof(A->control_ep));
    A->control_ep.self = A; A->control_ep.receive = ctrl_interpret;
    A->ctl->set_sink(A->ctl->self, &A->control_ep);
    return 0;
}

/* ── the REMOTE agent (born with a home control channel) ─────────────────────
 * Loads its transports, creates a control endpoint on the shm back-channel to
 * home, executes the instructions that arrive, then arms + runs + waits + tears
 * down.  Exit code is the delivery verdict when it hosts the counting sink. */
int fss_agent_run(const fss_model_loader_t *loader,
                  const char *inproc_plugin, const char *xport_dir,
                  const char *zrole, const char *zrv,
                  const char *breadcrumb, int frames, int period_us)
{
    struct fss_agent A;
    if (agent_open_transports(&A, loader, inproc_plugin, xport_dir,
                              zrole, zrv, frames, period_us)) return 1;

    if (fss_topology_transport_init(&A, breadcrumb)) return 1;

    for (int w = 0; w < 30000 && !A.done; w += 5) fss_msleep(5);
    if (!A.done) { fprintf(stderr, "[FAIL] agent: no DONE\n"); return 1; }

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
                            const char *zrole, const char *zrv,
                            int frames, int period_us)
{
    struct fss_agent *A = (struct fss_agent *)malloc(sizeof(*A));
    if (!A) return NULL;
    if (agent_open_transports(A, loader, inproc_plugin, xport_dir,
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
