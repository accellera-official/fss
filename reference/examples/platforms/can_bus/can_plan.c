/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * can_plan.c — the CAN platform expressed as a plan (see can_plan.h).
 *
 *   init ──socket/tx (TLM)──▶ ctrl ──can_tx/can_rx (CAN)──▶ dev
 *
 * plus a bidirectional fss/time edge on each hop and an upward fss/sim edge, so
 * a downstream node's readiness/teardown propagates up to init.  The data edge
 * into dev carries FLAG_COUNT: dev is the sink whose delivery is the verdict.
 * Edges are listed downstream-first (hop2 before hop1); wiring happens before
 * arming, so the order is only cosmetic.  Every edge's carrier round-trip id is
 * set unconditionally — an in-proc edge binds by identity and ignores it, a
 * cross edge serves/attaches a round-trip channel with it.
 */
#include "can_plan.h"
#include "fss/runtime/control_protocol.h"    /* FSS_CFLAG_COUNT */
#include "fss/known_carriers/tlm_id.h"       /* FSS_TLM_ROUND_TRIP  (hop1 data) */
#include "fss/known_carriers/can_id.h"       /* FSS_CAN_ROUND_TRIP  (hop2 data) */
#include "fss/protocols/time_sync.h"    /* FSS_TIME_ROUND_TRIP */
#include "fss/protocols/sim.h"          /* FSS_SIM_ROUND_TRIP  */

#include <string.h>

static void add_edge(fss_plan_t *p, const char *fn, const char *fe,
                     const char *tn, const char *te, uint32_t rt, uint32_t flags, int kind)
{
    fss_edge_spec *e = &p->edges[p->n_edges++];
    e->from_node = fn; e->from_ep = fe; e->to_node = tn; e->to_ep = te;
    e->roundtrip = rt; e->flags = flags; e->kind = kind;
}

int can_build_plan(fss_plan_t *plan,
                   int hop1_kind, int hop2_kind,
                   const char *inproc_plugin,
                   const char *transport_dir, const char *model_dir,
                   const char *zrv, const char *agent_binary,
                   const char *initiator, const char *controller, const char *device,
                   int frames, int period_us)
{
    memset(plan, 0, sizeof(*plan));

    plan->nodes[plan->n_nodes++] = (fss_node_spec){ "init", initiator };   /* depth 0 (root) */
    plan->nodes[plan->n_nodes++] = (fss_node_spec){ "ctrl", controller };  /* depth 1 */
    plan->nodes[plan->n_nodes++] = (fss_node_spec){ "dev",  device };      /* depth 2 (sink) */

    plan->root_node = "init";   /* hosted in-proc; its fss/sim is the readiness latch */
    plan->ctrl_node = "ctrl";   /* its host process is the zenoh star centre */

    plan->inproc_plugin = inproc_plugin;
    plan->transport_dir = transport_dir;
    plan->model_dir     = model_dir;
    plan->zrv           = zrv;
    plan->agent_binary  = agent_binary;
    plan->frames        = frames;
    plan->period_us     = period_us;
    plan->label         = "CAN";

    /* hop2 (ctrl <-> dev): data (the counted delivery edge), time both ways, sim up. */
    add_edge(plan, "ctrl", "can_tx",       "dev",  "can_rx",        FSS_CAN_ROUND_TRIP,  FSS_CFLAG_COUNT, hop2_kind);
    add_edge(plan, "ctrl", "fss/time/dev", "dev",  "fss/time",      FSS_TIME_ROUND_TRIP, 0,               hop2_kind);
    add_edge(plan, "dev",  "fss/time",      "ctrl", "fss/time/dev", FSS_TIME_ROUND_TRIP, 0,               hop2_kind);
    add_edge(plan, "dev",  "fss/sim",       "ctrl", "fss/sim/dev",  FSS_SIM_ROUND_TRIP,  0,               hop2_kind);

    /* hop1 (init <-> ctrl): data, time both ways, sim up. */
    add_edge(plan, "init", "socket",    "ctrl", "tx",           FSS_TLM_ROUND_TRIP,  0, hop1_kind);
    add_edge(plan, "init", "fss/time",  "ctrl", "fss/time",     FSS_TIME_ROUND_TRIP, 0, hop1_kind);
    add_edge(plan, "ctrl", "fss/time",  "init", "fss/time",     FSS_TIME_ROUND_TRIP, 0, hop1_kind);
    add_edge(plan, "ctrl", "fss/sim",   "init", "fss/sim/ctrl", FSS_SIM_ROUND_TRIP,  0, hop1_kind);

    return 0;
}
