/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * engine.c — the data-driven orchestrator engine (see engine.h).  NON-NORMATIVE.
 *
 * One engine, no per-topology launcher.  Placement falls out of the plan: nodes
 * joined by in-proc edges land in one process; the group holding the root node
 * is hosted in-proc by the orchestrator, the rest are exec'd agents.  Every node
 * — co-located or remote — is then driven through the SAME control protocol, so
 * `drive()` is byte-identical but for the last hop (a direct call for the in-proc
 * agent, a round-trip over shm/zenoh for a remote one).
 */
#include "fss/runtime/engine.h"
#include "fss/runtime/agent_core.h"
#include "fss/runtime/launcher.h"
#include "fss/runtime/orchestrator.h"
#include "fss/runtime/control_protocol.h"
#include "fss/runtime/model_cdylib.h"        /* the in-proc agent's model loader */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

/* The control-channel transport for a local fork: the orchestrator<->agent
 * bootstrap medium, named (not a path) and resolved through the standard
 * name->plugin resolver.  A networked launch would name a wire transport here. */
#define FSS_CONTROL_XPORT "shm"

/* One process group: a set of nodes joined by in-proc edges.  Exactly one group
 * (the one holding the root node) is hosted in-proc; the rest are exec'd. */
typedef struct {
    int   rep;          /* union-find canonical node index */
    int   is_p0;        /* hosts the root node -> in-proc agent, the orchestrator's process */
    int   depth;        /* max node index in the group (plan lists root-first: bigger = more downstream) */
    int   uses_zenoh;   /* an incident cross edge rides zenoh -> born with the zenoh plugin */
    int   hosts_ctrl;   /* the zenoh star centre -> rendezvous role "listen" */
    fss_agent_t     *local;   /* p0: the in-proc agent */
    pid_t            pid;     /* remote: the exec'd agent */
    fss_transport_t *ctl;     /* remote: orchestrator's TOPOLOGY control channel (pull responder) */
    fss_endpoint_t   cep;     /* remote: control responder endpoint (fss_plan_responder sink) */
    fss_transport_t *lc;      /* remote: orchestrator's SIM-CONTROL lifecycle channel (push) */
    fss_endpoint_t   lcep;    /* remote: lifecycle initiator endpoint (orchestrator -> agent stop) */
    char             plan[3000];  /* R11: this group's FULL build+wire steps, comma-separated JSON */
    size_t           plen;        /* bytes used in plan[] */
    char             planbuf[3072]; /* bracketed plan, held as the pull responder's ctx (must outlive) */
} group_t;

/* Append one build+wire step to a group's JSON plan (R5).  Steps are emitted as
 * comma-separated objects; the delivery wraps them in [ ... ].  Empty string
 * fields (a0/a1/a2/xport) are emitted as "" (the agent's parser defaults them
 * harmlessly). */
static void plan_add(group_t *g, uint32_t op, uint32_t rt, uint32_t flags,
                     const char *a0, const char *a1, const char *a2, const char *xport)
{
    char step[640];
    int n = snprintf(step, sizeof(step),
        "%s{\"op\":%u,\"rt\":%u,\"fl\":%u,\"a0\":\"%s\",\"a1\":\"%s\",\"a2\":\"%s\",\"xport\":\"%s\"}",
        g->plen ? "," : "", op, rt, flags,
        a0 ? a0 : "", a1 ? a1 : "", a2 ? a2 : "", xport ? xport : "");
    if (n < 0 || g->plen + (size_t)n >= sizeof(g->plan)) {
        fprintf(stderr, "[FAIL] engine: plan buffer overflow\n");
        return;
    }
    memcpy(g->plan + g->plen, step, (size_t)n);
    g->plen += (size_t)n;
}

static int node_index(const fss_plan_t *p, const char *name)
{
    for (int i = 0; i < p->n_nodes; i++) if (!strcmp(p->nodes[i].name, name)) return i;
    return -1;
}

/* The IDENTITY of a cross edge's channel: the endpoint whose sharing defines the
 * rendezvous.  A round-trip edge keys on its TARGET (fan-in: N initiators -> 1
 * target); a one-way edge keys on its SOURCE (fan-out: 1 initiator -> N targets).
 * Edges with the same identity share ONE channel.  (This is only for uniqueness
 * comparison; the endpoint string is NOT embedded in the POSIX channel name.) */
static void chan_ident(char *out, size_t n, const fss_edge_spec *ed)
{
    if (ed->roundtrip) snprintf(out, n, "%s/%s", ed->to_node,   ed->to_ep);
    else               snprintf(out, n, "%s/%s", ed->from_node, ed->from_ep);
}

static int uf_find(int *uf, int x) { while (uf[x] != x) { uf[x] = uf[uf[x]]; x = uf[x]; } return x; }

/* Drive one control instruction into a group's agent, uniformly: a direct call
 * for the in-proc agent, a round-trip over the control channel for a remote one.
 * `xport` names the data-edge transport (SERVER/CLIENT; "" or NULL otherwise). */
static int drive(group_t *g, uint32_t op, uint32_t rt, uint32_t flags,
                 const char *a0, const char *a1, const char *a2, const char *xport)
{
    fss_ctrl_instr in; memset(&in, 0, sizeof(in));
    in.op = op; in.roundtrip = rt; in.flags = flags;
    if (a0) snprintf(in.arg0, sizeof(in.arg0), "%s", a0);
    if (a1) snprintf(in.arg1, sizeof(in.arg1), "%s", a1);
    if (a2) snprintf(in.arg2, sizeof(in.arg2), "%s", a2);
    if (xport) snprintf(in.transport, sizeof(in.transport), "%s", xport);
    if (g->is_p0) return fss_agent_ctrl(g->local, &in);
    return fss_ctrl_send(&g->cep, &in);
}

int fss_orchestrate(const fss_plan_t *plan)
{
    int rc = 1;
    const int N = plan->n_nodes;
    long runkey = (long)getpid();          /* per-run key for channel names */
    fss_chan_lib shm; int have_shm = 0;    /* the orchestrator's control-channel lib */
    fss_fed_status fed = { 0 };
    fss_transport_t *prov[FSS_PLAN_MAX_EDGES]; int nprov = 0;  /* R11: orchestrator-provisioned data channels */

    /* ── placement: union nodes joined by an in-proc edge ──────────────────── */
    int uf[FSS_PLAN_MAX_NODES];
    for (int i = 0; i < N; i++) uf[i] = i;
    for (int e = 0; e < plan->n_edges; e++) {
        if (plan->edges[e].kind != FSS_XK_INPROC) continue;
        int a = node_index(plan, plan->edges[e].from_node);
        int b = node_index(plan, plan->edges[e].to_node);
        if (a < 0 || b < 0) { fprintf(stderr, "[FAIL] engine: edge names\n"); return 1; }
        uf[uf_find(uf, a)] = uf_find(uf, b);
    }

    group_t g[FSS_PLAN_MAX_NODES]; int ng = 0;
    int gof[FSS_PLAN_MAX_NODES];           /* node index -> group index */
    for (int i = 0; i < N; i++) {
        int r = uf_find(uf, i), gi = -1;
        for (int k = 0; k < ng; k++) if (g[k].rep == r) { gi = k; break; }
        if (gi < 0) { gi = ng++; memset(&g[gi], 0, sizeof(g[gi])); g[gi].rep = r; g[gi].depth = -1; }
        gof[i] = gi;
        if (i > g[gi].depth) g[gi].depth = i;   /* node index doubles as depth (root-first plan) */
    }

    int root_i = node_index(plan, plan->root_node);
    if (root_i < 0) { fprintf(stderr, "[FAIL] engine: no root node\n"); return 1; }
    int p0 = gof[root_i];
    g[p0].is_p0 = 1;
    if (plan->ctrl_node) { int c = node_index(plan, plan->ctrl_node); if (c >= 0) g[gof[c]].hosts_ctrl = 1; }
    for (int e = 0; e < plan->n_edges; e++) {   /* who needs the zenoh plugin */
        if (plan->edges[e].kind != FSS_XK_ZENOH) continue;
        g[gof[node_index(plan, plan->edges[e].from_node)]].uses_zenoh = 1;
        g[gof[node_index(plan, plan->edges[e].to_node)]].uses_zenoh   = 1;
    }

    /* ── bring up each group's agent ───────────────────────────────────────── */
    g[p0].local = fss_agent_open(&fss_model_cdylib, plan->inproc_plugin,
                                 plan->transport_dir, plan->model_dir,
                                 g[p0].hosts_ctrl ? "listen" : "connect", plan->zrv,
                                 plan->frames, plan->period_us);
    if (!g[p0].local) { fprintf(stderr, "[FAIL] engine: in-proc agent open\n"); return 1; }

    if (ng > 1) {
        if (!plan->agent_binary) { fprintf(stderr, "[FAIL] engine: cross-process needs an agent binary\n"); goto done; }
        /* The orchestrator's control-channel transport is resolved BY NAME
         * (FSS_CONTROL_XPORT) from the transport dir, the same resolver the agents
         * and data edges use, so no plugin path crosses the control bootstrap. */
        if (fss_load_channel_named(plan->transport_dir, FSS_CONTROL_XPORT, &shm)) goto done;
        have_shm = 1;
    }
    /* ── build each group's FULL plan: constructs sink-first, then its edges ──
     * R11: channels are provisioned up front (below), so an agent's whole
     * construct+attach plan is ONE pulled reply — no ordering constraint.  A
     * cross edge is a SERVER in the receiver's plan + a CLIENT in the sender's;
     * an in-proc edge is a BIND. */
    for (int i = N - 1; i >= 0; i--)
        plan_add(&g[gof[i]], FSS_OP_CONSTRUCT, 0, 0, plan->nodes[i].name, plan->nodes[i].model, NULL, NULL);

    /* ── channel identity -> shared channel index (ci) ────────────────────────
     * Name each cross channel by the ENDPOINT it rendezvous on (chan_ident),
     * not by the edge, so edges sharing that endpoint share ONE channel: fan-in
     * keys on the target, fan-out on the source (see chan_ident).  We collapse
     * each distinct identity to a small first-seen index ci, then keep TODAY's
     * short POSIX name format "e<runkey>_<ci>" — the identity string itself is
     * too long for the shm/sem name cap and is used for comparison only.  For
     * the current plan every identity is distinct, so ci is a 1:1 renumbering of
     * the edges -> same channel count and wiring (matrix stays byte-identical). */
    int  ci[FSS_PLAN_MAX_EDGES];
    char idents[FSS_PLAN_MAX_EDGES][192]; int n_ident = 0;
    for (int e = 0; e < plan->n_edges; e++) {
        char id[192];
        /* FAN-OUT per transport: zenoh/inproc realise "1 source -> N targets" on
         * ONE channel (a broadcast key / a shim), so their fan-out edges SHARE a
         * channel (source ident).  shm is 1-consumer SPSC — it CANNOT share a
         * segment, so each shm fan-out target needs its OWN channel; give every
         * shm edge a per-edge ident so it never collapses (the sender then shims
         * across the N segments, agent OP_CLIENT).  For every non-fan-out plan
         * (all idents already distinct, e.g. the 576 matrix) this is a no-op. */
        if (plan->edges[e].kind == FSS_XK_SHM) snprintf(id, sizeof(id), "shm#%d", e);
        else                                   chan_ident(id, sizeof(id), &plan->edges[e]);
        int found = -1;
        for (int j = 0; j < n_ident; j++) if (!strcmp(idents[j], id)) { found = j; break; }
        if (found < 0) { found = n_ident; snprintf(idents[n_ident++], sizeof(idents[0]), "%s", id); }
        ci[e] = found;
    }

    int client_ci[FSS_PLAN_MAX_EDGES]; for (int j = 0; j < FSS_PLAN_MAX_EDGES; j++) client_ci[j] = 0;
    int server_ci[FSS_PLAN_MAX_EDGES]; for (int j = 0; j < FSS_PLAN_MAX_EDGES; j++) server_ci[j] = 0;
    for (int e = 0; e < plan->n_edges; e++) {
        const fss_edge_spec *ed = &plan->edges[e];
        int fgi = gof[node_index(plan, ed->from_node)];
        int tgi = gof[node_index(plan, ed->to_node)];
        char fromloc[96]; snprintf(fromloc, sizeof(fromloc), "%s/%s", ed->from_node, ed->from_ep);
        char toloc[96];   snprintf(toloc,   sizeof(toloc),   "%s/%s", ed->to_node,   ed->to_ep);
        if (fgi == tgi) {
            plan_add(&g[fgi], FSS_OP_BIND, 0, ed->flags, fromloc, toloc, NULL, NULL);
        } else {
            const char *xport = fss_xk_name(ed->kind);
            char ch[64]; snprintf(ch, sizeof(ch), "e%ld_%d", runkey, ci[e]);
            /* TARGET side attaches a server.  Round-trip FAN-IN (N initiators -> 1
             * shared target on zenoh/inproc, e.g. the pullers' config edges into
             * init/fss/config) collapses the N edges onto ONE target ci, so the
             * target declares its server ONCE — a 2nd OP_SERVER would re-declare the
             * same queryable / re-attach the same sink.  Emit it on the FIRST edge of
             * a shared round-trip ci: this is the exact MIRROR of the one-way
             * source-side OP_CLIENT dedup below (fan-out).  shm gives each round-trip
             * edge its OWN ci (per-edge shm# ident above), so this naturally emits a
             * server per segment — the responder sink attaches to each, one reader
             * thread per segment into the one reentrant sink (the fan-in spike). */
            if (ed->roundtrip && server_ci[ci[e]]) { /* target already serves this shared round-trip channel */ }
            else { plan_add(&g[tgi], FSS_OP_SERVER, ed->roundtrip, ed->flags & FSS_CFLAG_COUNT, toloc, ch, NULL, xport);
                   server_ci[ci[e]] = 1; }
            /* One-way FAN-OUT: when N targets share ONE channel (zenoh/inproc, same
             * ci), the source attaches INITIATOR to that channel ONCE — a 2nd
             * OP_CLIENT would rebind the same source to the same channel.  Emit the
             * source-side client only on the FIRST edge of a shared one-way ci; the
             * broadcast reaches all subscribers.  shm gives each fan-out edge its
             * OWN ci (above), so this naturally emits a client per shm segment (the
             * sender's agent shims across them).  Round-trip edges never dedupe here
             * (a fan-in's N INITIATORS are distinct sources, each its own client). */
            if (ed->roundtrip == 0 && client_ci[ci[e]]) { /* source already attached to this shared channel */ }
            else { plan_add(&g[fgi], FSS_OP_CLIENT, ed->roundtrip, ed->flags & FSS_CFLAG_OPTIONAL, fromloc, ch, ed->to_ep, xport);
                   client_ci[ci[e]] = 1; }
        }
    }

    /* ── R11: the orchestrator PROVISIONS every cross SHM channel up front ────
     * so nodes only ATTACH — no node creates a channel, so no create-race and no
     * ordering dependency.  zenoh is a symmetric keyed medium (no create), so
     * only shm channels are provisioned; a zenoh edge's two ends just declare.
     * Channels are shared by identity (ci), so provision each DISTINCT ci once. */
    int prov_ci[FSS_PLAN_MAX_EDGES]; for (int j = 0; j < FSS_PLAN_MAX_EDGES; j++) prov_ci[j] = 0;
    for (int e = 0; e < plan->n_edges; e++) {
        const fss_edge_spec *ed = &plan->edges[e];
        if (ed->kind != FSS_XK_SHM) continue;
        if (gof[node_index(plan, ed->from_node)] == gof[node_index(plan, ed->to_node)]) continue;
        if (prov_ci[ci[e]]) continue;   /* a shared channel is provisioned once */
        prov_ci[ci[e]] = 1;
        char ch[64]; snprintf(ch, sizeof(ch), "e%ld_%d", runkey, ci[e]);
        fss_transport_t *pt = fss_chan_create_retry(&shm, "");
        if (!pt) { fprintf(stderr, "[FAIL] engine: provision create %s\n", ch); goto done; }
        if (!fss_chan_open_retry(pt, ch, ed->roundtrip, 1 /*owner: orchestrator creates the medium*/)) {
            fprintf(stderr, "[FAIL] engine: provision channel %s\n", ch); shm.destroy(pt); goto done; }
        prov[nprov++] = pt;
    }

    /* ── per remote group: orchestrator OWNS the TOPOLOGY control channel (a PULL
     * responder holding the group's plan) + a SEPARATE SIM-CONTROL lifecycle
     * channel (push stop).  Then launch the agent, which pulls its plan and
     * builds + attaches + arms autonomously (R11 two-plane split). ─────────── */
    for (int k = 0; k < ng; k++) {
        if (g[k].is_p0) continue;
        char ctl_name[64]; snprintf(ctl_name, sizeof(ctl_name), "ctl%ld_%d", runkey, k);
        char lc_name[64];  snprintf(lc_name,  sizeof(lc_name),  "lc%ld_%d",  runkey, k);
        snprintf(g[k].planbuf, sizeof(g[k].planbuf), "[%s]", g[k].plan);   /* pull responder ctx (must outlive) */

        /* topology channel: orchestrator creates it + installs the pull responder. */
        g[k].ctl = fss_chan_create_retry(&shm, "");
        if (!g[k].ctl) { fprintf(stderr, "[FAIL] engine: control create %d\n", k); goto done; }
        fss_channel_t *cch = fss_chan_open_retry(g[k].ctl, ctl_name, 1 /*round-trip*/, 1 /*owner*/);
        if (!cch) { fprintf(stderr, "[FAIL] engine: control channel %d\n", k); goto done; }
        memset(&g[k].cep, 0, sizeof(g[k].cep));
        g[k].cep.self = g[k].planbuf; g[k].cep.receive = fss_plan_responder;
        g[k].ctl->attach(g[k].ctl->self, cch, &g[k].cep, FSS_ROLE_TARGET);

        /* lifecycle channel: orchestrator creates it + is the initiator that
         * pushes the stop signal (one-way; sim-control plane, NOT topology). */
        g[k].lc = fss_chan_create_retry(&shm, "");
        if (!g[k].lc) { fprintf(stderr, "[FAIL] engine: lifecycle create %d\n", k); goto done; }
        fss_channel_t *lch = fss_chan_open_retry(g[k].lc, lc_name, 0 /*one-way*/, 1 /*owner*/);
        if (!lch) { fprintf(stderr, "[FAIL] engine: lifecycle channel %d\n", k); goto done; }
        memset(&g[k].lcep, 0, sizeof(g[k].lcep));
        g[k].lc->attach(g[k].lc->self, lch, &g[k].lcep, FSS_ROLE_INITIATOR);

        char bc[384];
        snprintf(bc, sizeof(bc),
                 "{\"transport\":\"%s\",\"control\":\"%s\",\"lifecycle\":\"%s\"}",
                 FSS_CONTROL_XPORT, ctl_name, lc_name);
        fss_born_with bw = { plan->inproc_plugin, plan->transport_dir, plan->model_dir,
                             g[k].hosts_ctrl ? "listen" : "connect", plan->zrv,
                             bc, plan->frames, plan->period_us };
        g[k].pid = fss_launch_agent(plan->agent_binary, &bw);
        if (g[k].pid < 0) { fprintf(stderr, "[FAIL] engine: launch group %d\n", k); goto done; }
    }

    /* ── p0 (in-proc): run its full plan directly, install the root latch, arm.
     * Remote agents pull + build + attach + arm on their own; the sim readiness
     * wave gates the source until the sinks are up. */
    { char full[3072]; snprintf(full, sizeof(full), "[%s]", g[p0].plan);
      if (fss_agent_run_plan(g[p0].local, full) != 0) {
          fprintf(stderr, "[FAIL] engine: run p0 plan\n"); goto done; } }
    { fss_endpoint_t *rs = fss_agent_endpoint(g[p0].local, plan->root_node, "fss/sim");
      if (rs) { rs->send = fss_fed_status_receive; rs->send_ctx = &fed; } }
    fss_agent_arm(g[p0].local);

    if (!fss_wait_for_flag(&fed.ready, 30000)) fprintf(stderr, "[WARN] engine: federation not ready\n");

    /* ── completion: EVERY group hosting a COUNT edge's sink is the verdict ────
     * Fan-out (1 source -> N counted targets) yields N count sinks: with N in
     * separate processes (shm/zenoh) each remote agent's EXIT CODE is its own
     * delivery verdict, and with N in ONE process (in-proc) that agent counts
     * frames*n_counted (agent_wait_delivery).  The run PASSES only when every
     * distinct count-sink group completes — so a target that silently received
     * nothing FAILS the run (no vacuous pass).  The single-device path has one
     * count edge -> one group, exactly as before. */
    { int cgi[FSS_PLAN_MAX_NODES]; int ncg = 0;
      for (int e = 0; e < plan->n_edges; e++) {
          if (!(plan->edges[e].flags & FSS_CFLAG_COUNT)) continue;
          int gi = gof[node_index(plan, plan->edges[e].to_node)];
          int seen = 0; for (int j = 0; j < ncg; j++) if (cgi[j] == gi) { seen = 1; break; }
          if (!seen) cgi[ncg++] = gi;
      }
      if (ncg == 0) cgi[ncg++] = p0;

      struct timespec ta, tb; clock_gettime(CLOCK_MONOTONIC, &ta);
      int ok = 1;
      for (int j = 0; j < ncg; j++) {
          group_t *cg = &g[cgi[j]];
          if (cg->is_p0) { if (!fss_agent_wait_delivery(cg->local)) ok = 0; }
          else { int ws = 0; waitpid(cg->pid, &ws, 0); cg->pid = -1;
                 if (!(WIFEXITED(ws) && WEXITSTATUS(ws) == 0)) ok = 0; }
      }
      clock_gettime(CLOCK_MONOTONIC, &tb);

      const char *lbl = plan->label ? plan->label : "FSS";
      if (ok) {
          double ns = (double)(tb.tv_sec - ta.tv_sec) * 1e9 + (double)(tb.tv_nsec - ta.tv_nsec);
          printf("PLATFORM %s PASS: acked=%d/%d\n", lbl, plan->frames, plan->frames);
          printf("PLATFORM %s PERF: frames=%d ns_per_txn=%.1f txns_per_sec=%.0f\n",
                 lbl, plan->frames, ns / plan->frames, ns > 0 ? plan->frames * 1e9 / ns : 0);
          rc = 0;
      } else fprintf(stderr, "[FAIL] engine: delivery incomplete\n");
    }

done:
    /* stop & reap every still-live remote group.  R11: stop is a SIM-CONTROL push
     * on the LIFECYCLE channel (a control::instr{STOP} one-way), NOT on the pull
     * topology channel — the two planes stay separate. */
    for (int k = 0; k < ng; k++) {
        if (g[k].is_p0 || g[k].pid <= 0) continue;
        if (g[k].lcep.send) {
            fss_ctrl_instr in; memset(&in, 0, sizeof(in)); in.op = FSS_OP_STOP;
            fss_ctrl_send(&g[k].lcep, &in);   /* one-way lifecycle push */
        }
        int ws; waitpid(g[k].pid, &ws, 0); g[k].pid = -1;
    }
    if (g[p0].local) { fss_agent_stop_and_close(g[p0].local); g[p0].local = NULL; }
    /* Destroy per-group control + lifecycle channels, then the provisioned data
     * channels last: the creator's shm_unlink frees the names, agent mappings
     * persist until they exit. */
    for (int k = 0; k < ng; k++) {
        if (g[k].is_p0) continue;
        if (g[k].ctl) { shm.destroy(g[k].ctl); g[k].ctl = NULL; }
        if (g[k].lc)  { shm.destroy(g[k].lc);  g[k].lc  = NULL; }
    }
    for (int i = 0; i < nprov; i++) shm.destroy(prov[i]);
    (void)have_shm;
    return rc;
}
