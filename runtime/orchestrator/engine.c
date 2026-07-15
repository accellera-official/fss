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
    fss_transport_t *ctl;     /* remote: the orchestrator's control channel to it */
    fss_endpoint_t   cep;     /* remote: the control endpoint (requester side) */
} group_t;

static int node_index(const fss_plan_t *p, const char *name)
{
    for (int i = 0; i < p->n_nodes; i++) if (!strcmp(p->nodes[i].name, name)) return i;
    return -1;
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
    fss_fed_status fed = { 0, 0 };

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
                                 plan->transport_dir,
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
    for (int k = 0; k < ng; k++) {
        if (g[k].is_p0) continue;
        char ctl_name[64]; snprintf(ctl_name, sizeof(ctl_name), "ctl%ld_%d", runkey, k);
        /* Breadcrumb: the control transport NAME (not a path) + its create() config.
         * The agent resolves the name through the SAME path a data edge does
         * (transport dir + fss_transport_name() confirmation); it is medium-agnostic
         * and just create()s what we name.  Choosing zenoh for control here would be
         * a one-word change to FSS_CONTROL_XPORT. */
        char bc[320];
        snprintf(bc, sizeof(bc), "{\"transport\":\"%s\",\"config\":\"create-rr:%s\"}",
                 FSS_CONTROL_XPORT, ctl_name);
        fss_born_with bw = { plan->inproc_plugin, plan->transport_dir,
                             g[k].hosts_ctrl ? "listen" : "connect", plan->zrv,
                             bc, plan->frames, plan->period_us };
        g[k].pid = fss_launch_agent(plan->agent_binary, &bw);
        if (g[k].pid < 0) { fprintf(stderr, "[FAIL] engine: launch group %d\n", k); goto done; }
        char c[128]; snprintf(c, sizeof(c), "attach-rr:%s", ctl_name);
        g[k].ctl = fss_chan_create_retry(&shm, c);
        if (!g[k].ctl) { fprintf(stderr, "[FAIL] engine: control attach %d\n", k); goto done; }
        memset(&g[k].cep, 0, sizeof(g[k].cep));
        if (g[k].ctl->bind(g[k].ctl->self, &g[k].cep, ctl_name) != FSS_SEND_OK) {
            fprintf(stderr, "[FAIL] engine: control bind %d\n", k); goto done; }
    }

    /* ── construct every node (sink-first: reverse plan order) ─────────────── */
    for (int i = N - 1; i >= 0; i--)
        if (drive(&g[gof[i]], FSS_OP_CONSTRUCT, 0, 0, plan->nodes[i].name, plan->nodes[i].model, NULL, NULL) != 0) {
            fprintf(stderr, "[FAIL] engine: construct %s\n", plan->nodes[i].name); goto done; }

    /* the readiness latch on the root node's fss/sim (root is always in p0). */
    { fss_endpoint_t *rs = fss_agent_endpoint(g[p0].local, plan->root_node, "fss/sim");
      if (rs) { rs->send = fss_fed_status_receive; rs->send_ctx = &fed; } }

    /* ── wire every edge ───────────────────────────────────────────────────── */
    for (int e = 0; e < plan->n_edges; e++) {
        const fss_edge_spec *ed = &plan->edges[e];
        group_t *fg = &g[gof[node_index(plan, ed->from_node)]];
        group_t *tg = &g[gof[node_index(plan, ed->to_node)]];
        char fromloc[96]; snprintf(fromloc, sizeof(fromloc), "%s/%s", ed->from_node, ed->from_ep);
        char toloc[96];   snprintf(toloc,   sizeof(toloc),   "%s/%s", ed->to_node,   ed->to_ep);
        if (fg == tg) {   /* same group: in-process bind (COUNT taps the data edge) */
            if (drive(fg, FSS_OP_BIND, 0, ed->flags, fromloc, toloc, NULL, NULL) != 0) {
                fprintf(stderr, "[FAIL] engine: bind %s -> %s\n", fromloc, toloc); goto done; }
        } else {          /* cross edge: server at the receiver, client at the sender.
                           * The data-edge transport is NAMED (control::Transport);
                           * the agent resolves it to a plugin and loads it lazily. */
            const char *xport = fss_xk_name(ed->kind);
            char ch[64]; snprintf(ch, sizeof(ch), "e%ld_%d", runkey, e);
            if (drive(tg, FSS_OP_SERVER, ed->roundtrip, ed->flags & FSS_CFLAG_COUNT, toloc, ch, NULL, xport) != 0) {
                fprintf(stderr, "[FAIL] engine: server %s\n", toloc); goto done; }
            if (drive(fg, FSS_OP_CLIENT, ed->roundtrip, ed->flags & FSS_CFLAG_OPTIONAL, fromloc, ch, ed->to_ep, xport) != 0) {
                fprintf(stderr, "[FAIL] engine: client %s\n", fromloc); goto done; }
        }
    }

    /* ── arm sink-first: deepest group first, the root's in-proc group last ──
     * OP_DONE tells a remote agent to arm+run+wait; the in-proc agent is armed
     * directly.  Order by group depth descending. */
    { int order[FSS_PLAN_MAX_NODES];
      for (int i = 0; i < ng; i++) order[i] = i;
      for (int i = 1; i < ng; i++) { int v = order[i], j = i - 1;
          while (j >= 0 && g[order[j]].depth < g[v].depth) { order[j+1] = order[j]; j--; }
          order[j+1] = v; }
      for (int k = 0; k < ng; k++) {
          group_t *gk = &g[order[k]];
          if (gk->is_p0) fss_agent_arm(gk->local);
          else if (drive(gk, FSS_OP_DONE, 0, 0, NULL, NULL, NULL, NULL) != 0) {
              fprintf(stderr, "[FAIL] engine: DONE\n"); goto done; }
      } }

    if (!fss_wait_for_flag(&fed.ready, 30000)) fprintf(stderr, "[WARN] engine: federation not ready\n");

    /* ── completion: the group hosting the COUNT edge's sink is the verdict ── */
    { int count_node = -1;
      for (int e = 0; e < plan->n_edges; e++)
          if (plan->edges[e].flags & FSS_CFLAG_COUNT) { count_node = node_index(plan, plan->edges[e].to_node); break; }
      group_t *cg = (count_node >= 0) ? &g[gof[count_node]] : &g[p0];

      struct timespec ta, tb; clock_gettime(CLOCK_MONOTONIC, &ta);
      int ok;
      if (cg->is_p0) ok = fss_agent_wait_delivery(cg->local);
      else { int ws = 0; waitpid(cg->pid, &ws, 0); cg->pid = -1; ok = (WIFEXITED(ws) && WEXITSTATUS(ws) == 0); }
      clock_gettime(CLOCK_MONOTONIC, &tb);

      if (ok) {
          double ns = (double)(tb.tv_sec - ta.tv_sec) * 1e9 + (double)(tb.tv_nsec - ta.tv_nsec);
          printf("PLATFORM CAN PASS: acked=%d/%d\n", plan->frames, plan->frames);
          printf("PLATFORM CAN PERF: frames=%d ns_per_txn=%.1f txns_per_sec=%.0f\n",
                 plan->frames, ns / plan->frames, ns > 0 ? plan->frames * 1e9 / ns : 0);
          rc = 0;
      } else fprintf(stderr, "[FAIL] engine: delivery incomplete\n");
    }

done:
    /* stop & reap every still-live remote group, then tear down the in-proc
     * agent (after the remotes, for channel-teardown ordering), then destroy the
     * orchestrator's control channels. */
    for (int k = 0; k < ng; k++) {
        if (g[k].is_p0 || g[k].pid <= 0) continue;
        if (g[k].cep.send) drive(&g[k], FSS_OP_STOP, 0, 0, NULL, NULL, NULL, NULL);
        int ws; waitpid(g[k].pid, &ws, 0); g[k].pid = -1;
    }
    if (g[p0].local) { fss_agent_stop_and_close(g[p0].local); g[p0].local = NULL; }
    for (int k = 0; k < ng; k++) if (!g[k].is_p0 && g[k].ctl) { shm.destroy(g[k].ctl); g[k].ctl = NULL; }
    (void)have_shm;
    return rc;
}
