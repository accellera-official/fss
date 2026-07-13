/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss/runtime/orchestrator.h — ring-3 orchestrator scaffolding (NON-NORMATIVE).
 *
 * The shared machinery an orchestrator uses to drive agents into a federation,
 * plus the low-level transport plumbing both the orchestrator and the agents
 * lean on.  None of this is FSS-standard: it is a reference runtime.  Two
 * groups live here:
 *
 *   1. Transport plumbing (shared with the agent): load a transport plugin by
 *      the standard factory symbols, retry create against a not-yet-ready peer,
 *      and build the kind-aware channel config / bind-locator strings (shm vs
 *      zenoh).  The agent constructs on inproc and channels on shm/zenoh; the
 *      orchestrator builds its own half of each cross edge.
 *
 *   2. Orchestrator scaffolding (the launcher's taps, NOT artefact endpoints):
 *      the frame-count oracle, the federation-status latch, the config
 *      responder, the sim arming primitive, and the drivers that push control
 *      instructions to an agent (ctrl_send) and build the orchestrator's half
 *      of a cross channel (orch_server / orch_client).  In the theory these
 *      belong to the orchestrator; FLAGGED as a model seam where the taps sit
 *      on the agent because it owns the process.
 *
 * As the restructure proceeds (agent-core, collapsed launcher) the agent-only
 * plumbing and the orchestrator-only scaffolding will resettle; today they
 * share this one transitional component so every cell stays green.
 */
#ifndef FSS_RUNTIME_ORCHESTRATOR_H
#define FSS_RUNTIME_ORCHESTRATOR_H

#include "fss/transport_abi.h"

#include <stddef.h>   /* size_t */
#include <stdint.h>   /* uint32_t */

#ifdef __cplusplus
extern "C" {
#endif

/* sim::event codes the readiness wave / teardown use (see core_protocols/sim). */
#define FSS_SIM_BOUND      0u
#define FSS_SIM_ELABORATED 1u
#define FSS_SIM_STARTED    2u
#define FSS_SIM_STOPPED    5u

/* ── transport plugin loading ───────────────────────────────────────────────
 * A transport is a plugin exporting the standard factory symbols; the runtime
 * resolves only those (never a per-transport symbol — the inbound sink is
 * installed through the vtable's set_sink slot). */
typedef fss_transport_t *(*fss_create_fn_t)(const char *);
typedef void             (*fss_destroy_fn_t)(fss_transport_t *);

/* The agent's construction transport (in-proc): factory symbols only. */
typedef struct { void *dl; fss_create_fn_t create; fss_destroy_fn_t destroy; } fss_inproc_lib;
int  fss_load_inproc(const char *plugin, fss_inproc_lib *lib);

/* A cross-process CHANNEL transport (shm or zenoh): factory symbols only; the
 * receive sink is installed via t->set_sink. */
typedef struct { void *dl; fss_create_fn_t create; fss_destroy_fn_t destroy; } fss_chan_lib;
int  fss_load_channel(const char *plugin, fss_chan_lib *lib);
/* Create a channel transport, retrying briefly against a peer that has not yet
 * created its end of the segment/session. */
fss_transport_t *fss_chan_create_retry(fss_chan_lib *lib, const char *cfg);

/* ── kind-aware channel config / locator strings (shm OR zenoh) ──────────────
 * shm: named segment ("create[-rr]:name" / "attach[-rr]:name", bind "name/ep").
 * zenoh: a keyed view on the process's shared session (a config carrying the
 * key + the pubsub/round-trip shape + the process rendezvous role + endpoint;
 * bind locator is the bare key). */
void fss_chan_server_cfg(int zenoh, int rt, const char *name,
                         const char *role, const char *zrv, char *out, size_t n);
void fss_chan_client_cfg(int zenoh, int rt, const char *name,
                         const char *role, const char *zrv, char *out, size_t n);
void fss_chan_bind_loc(int zenoh, const char *name, const char *ep, char *out, size_t n);

/* ── orchestrator taps (NOT artefact endpoints — a model seam, FLAGGED) ──────
 * The frame-count oracle: an endpoint whose receive forwards to an inner sink
 * and increments a counter, so the launcher can measure delivery. */
typedef struct { fss_endpoint_t *inner; volatile int *count; } fss_counting_ctx;
int  fss_counting_receive(void *self, fss_carrier_t *c);
int  fss_wait_for_count(volatile int *count, int target, int timeout_ms);

/* Fire a sim::event of `code` into a node's fss/sim endpoint (arming/teardown). */
void fss_local_sim(fss_endpoint_t *sim, uint32_t code);

/* The federation-status latch: watches init's fss/sim for Elaborated/Stopped. */
typedef struct { volatile int ready; volatile int done; } fss_fed_status;
int  fss_fed_status_receive(void *self, fss_carrier_t *c);
int  fss_wait_for_flag(volatile int *flag, int timeout_ms);

/* Build the run config JSON (frames [+ period_us]) each node pulls locally. */
void fss_build_config_json(int frames, int period_us, char *out, size_t n);
/* The config responder: answers a config pull in place (self = the JSON). */
int  fss_config_responder(void *self, fss_carrier_t *c);

/* Send one control instruction to an agent, round-trip; returns the agent's
 * status (or -1 on transport failure). */
int  fss_ctrl_send(fss_endpoint_t *cep, uint32_t op, uint32_t rt, uint32_t flags,
                   const char *a0, const char *a1, const char *a2);

/* The orchestrator's half of a cross edge (kind-aware).  server: create + wire
 * the given sink; client: attach + bind to name/ep.  role/zrv/settled are used
 * for zenoh only (the client's one-shot settle lets the shared session
 * rendezvous before the first cross-session bind). */
fss_transport_t *fss_orch_server(fss_chan_lib *lib, int zenoh, int rt, const char *name,
                                 const char *role, const char *zrv, fss_endpoint_t *sink);
fss_transport_t *fss_orch_client(fss_chan_lib *lib, int zenoh, int rt, const char *name,
                                 const char *role, const char *zrv, int *settled,
                                 fss_endpoint_t *local, const char *ep);

/* Small sleep helper (ms). */
void fss_msleep(long ms);

#ifdef __cplusplus
}
#endif
#endif
