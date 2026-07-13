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
 */
#include "fss/runtime/agent_core.h"
#include "fss/runtime/orchestrator.h"        /* shared plumbing + taps */
#include "fss/runtime/control_protocol.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

fss_node_t *fss_reg_find(fss_reg_entry *reg, int n, const char *name)
{
    for (int i = 0; i < n; i++) if (!strcmp(reg[i].name, name)) return reg[i].node;
    return NULL;
}

/* The agent's whole state.  It is born with only its construction transport
 * (inproc), its back-channel (shm) + home locator, and (for zenoh edges) the
 * zenoh plugin + rendezvous role/endpoint.  It holds NO topology map: it creates
 * a control endpoint, then executes whatever instructions arrive. */
#define MAX_CH 8
typedef struct {
    const fss_model_loader_t *loader;     /* the per-language model seam */
    fss_transport_t *inproc;              /* construction transport (construct-here) */
    fss_chan_lib     shm;                 /* channel transport (born-with back-channel medium; also shm data) */
    fss_chan_lib     zen; int have_zen;   /* the zenoh channel transport, loaded only for zenoh hops */
    int              zen_settled;         /* one-shot 1s settle before the first zenoh client bind */
    const char      *zrole, *zrv;         /* this process's zenoh rendezvous role + endpoint */
    fss_reg_entry    reg[FSS_MAX_NODES]; int nreg;
    fss_transport_t *inbound[MAX_CH];  char in_zen[MAX_CH];  int n_inbound;   /* servers: destroy BEFORE close(node) */
    fss_transport_t *outbound[MAX_CH]; char out_zen[MAX_CH]; int n_outbound;  /* clients: destroy AFTER close(node) */
    fss_counting_ctx cs;                  /* the frame-count oracle (one data sink) */
    fss_endpoint_t   count_sink;          /* persistent sink endpoint wrapping the data ep */
    volatile int     count;
    volatile int     counting;            /* set once a FLAG_COUNT sink is installed: this agent hosts dev */
    volatile int     done;
    volatile int     stop;                /* OP_STOP arrived (non-counting agent teardown trigger) */
    char             cfg_json[64];        /* run config; each process configures its own nodes LOCALLY */
} agent_state;

/* Resolve "node/ep" against the agent's registry (node names have no '/'; the ep
 * name may, e.g. "fss/time").  Endpoint resolution goes through the model loader
 * (a cdylib delegates to the inproc transport; another language may not). */
static fss_endpoint_t *agent_resolve(agent_state *A, const char *node_ep)
{
    char buf[64]; snprintf(buf, sizeof(buf), "%s", node_ep);
    char *slash = strchr(buf, '/');
    if (!slash) return NULL;
    *slash = '\0';
    fss_node_t *n = fss_reg_find(A->reg, A->nreg, buf);
    if (!n) return NULL;
    return A->loader->get_endpoint(A->loader->self, A->inproc, n, slash + 1);
}

/* The instruction interpreter (runs on the shm control reader thread).  Each op
 * mutates agent_state; the main thread proceeds on OP_DONE. */
static int ctrl_interpret(void *self, fss_carrier_t *c)
{
    agent_state *A = (agent_state *)self;
    if (!c || !c->data_ptr || c->data_size < sizeof(fss_ctrl_instr)) return FSS_SEND_NO_RECEIVER;
    fss_ctrl_instr *in = (fss_ctrl_instr *)c->data_ptr;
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
        int zenoh = (in->flags & FSS_CFLAG_ZENOH) != 0;
        fss_chan_lib *lib = zenoh ? &A->zen : &A->shm;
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
        A->in_zen[A->n_inbound] = (char)zenoh;
        A->inbound[A->n_inbound++] = t;
        break;
    }
    case FSS_OP_CLIENT: {   /* outbound channel: attach[-rr] arg1, bind arg0 -> peer */
        int zenoh = (in->flags & FSS_CFLAG_ZENOH) != 0;
        fss_chan_lib *lib = zenoh ? &A->zen : &A->shm;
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
        A->out_zen[A->n_outbound] = (char)zenoh;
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

int fss_agent_run(const fss_model_loader_t *loader,
                  const char *inproc_plugin, const char *shm_plugin,
                  const char *zenoh_plugin, const char *zrole, const char *zrv,
                  const char *home_locator, int frames, int period_us)
{
    agent_state A; memset(&A, 0, sizeof(A));
    A.loader = loader; A.zrole = zrole; A.zrv = zrv;
    fss_build_config_json(frames, period_us, A.cfg_json, sizeof(A.cfg_json));

    fss_inproc_lib ilib;
    if (fss_load_inproc(inproc_plugin, &ilib)) return 1;
    A.inproc = ilib.create(NULL);
    if (!A.inproc) { fprintf(stderr, "[FAIL] agent: inproc create\n"); return 1; }
    if (fss_load_channel(shm_plugin, &A.shm)) return 1;
    if (zenoh_plugin) { if (fss_load_channel(zenoh_plugin, &A.zen)) return 1; A.have_zen = 1; }

    char cfg[256];
    snprintf(cfg, sizeof(cfg), "create-rr:%s", home_locator);
    fss_transport_t *ctl = fss_chan_create_retry(&A.shm, cfg);
    if (!ctl) { fprintf(stderr, "[FAIL] agent: control create(%s)\n", cfg); return 1; }
    fss_endpoint_t control; memset(&control, 0, sizeof(control));
    control.self = &A; control.receive = ctrl_interpret;
    ctl->set_sink(ctl->self, &control);

    for (int w = 0; w < 30000 && !A.done; w += 5) fss_msleep(5);
    if (!A.done) { fprintf(stderr, "[FAIL] agent: no DONE\n"); return 1; }

    /* each process configures ITS OWN nodes locally: the run JSON is identical
     * everywhere (born-with frames/period), so a node's config pull is served by a
     * local responder — no config channel crosses the process boundary (which would
     * be a leaf-to-leaf link a zenoh star cannot route).  Optional: absent on
     * rust/fmi controllers. */
    for (int i = 0; i < A.nreg; i++) {
        fss_endpoint_t *cfg_ep = A.loader->get_endpoint(A.loader->self, A.inproc, A.reg[i].node, "fss/config");
        if (cfg_ep) { cfg_ep->send = fss_config_responder; cfg_ep->send_ctx = A.cfg_json; }
    }

    /* arm every hosted node (SIM_BOUND), sink-first (last-constructed first — the
     * orchestrator constructs the sink dev before ctrl).  A sink node runs at once
     * and reports Elaborated UP; its config pull fires here (fss/config is local). */
    for (int i = A.nreg - 1; i >= 0; i--)
        fss_local_sim(A.loader->get_endpoint(A.loader->self, A.inproc, A.reg[i].node, "fss/sim"), FSS_SIM_BOUND);

    /* A counting agent hosts dev: it self-stops once the frames land, and its exit
     * code is the delivery oracle.  A non-counting agent (e.g. a lone ctrl in the
     * shm/shm split) has no local frame count; the orchestrator tells it when to
     * tear down (OP_STOP), after the dev-hosting agent has reported delivery. */
    int ok;
    if (A.counting) {
        ok = fss_wait_for_count(&A.count, frames, 15000);
    } else {
        for (int w = 0; w < 30000 && !A.stop; w += 5) fss_msleep(5);
        ok = A.stop ? 1 : 0;
    }

    for (int i = 0; i < A.nreg; i++)
        fss_local_sim(A.loader->get_endpoint(A.loader->self, A.inproc, A.reg[i].node, "fss/sim"), FSS_SIM_STOPPED);
    fss_msleep(200);

    /* teardown: inbound (readers sink INTO our nodes) BEFORE close; outbound (our
     * clock sends THROUGH them, close joins the clock) AFTER close; then control +
     * construction transport.  The construction transport is separate from every
     * channel, so all inbound channels must die before close frees the endpoints.
     * The loader's destroy sits exactly at close(node). */
    for (int i = 0; i < A.n_inbound; i++)  (A.in_zen[i]  ? &A.zen : &A.shm)->destroy(A.inbound[i]);
    for (int i = 0; i < A.nreg; i++)       A.loader->destroy(A.loader->self, A.inproc, A.reg[i].node);
    for (int i = 0; i < A.n_outbound; i++) (A.out_zen[i] ? &A.zen : &A.shm)->destroy(A.outbound[i]);
    A.shm.destroy(ctl);
    ilib.destroy(A.inproc);
    if (!ok) fprintf(stderr, "[FAIL] agent: count=%d/%d\n", A.count, frames);
    return ok ? 0 : 1;
}
