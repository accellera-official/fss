/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * shm.h — cross-process shared-memory FSS transport plugin (v0.1).
 *
 * A loadable transport PLUGIN: exports the well-known factory symbols
 * `fss_transport_create` / `fss_transport_destroy` (fss/transport_abi.h),
 * which a host resolves after dlopening this module.  Like every transport it
 * can instantiate an artefact via open() — the universal "instantiate + connect
 * a node here" verb — hosting it in THIS (the receiver's) process; across the
 * boundary it bridges to a PEER PROCESS over a POSIX shared-memory segment +
 * named-semaphore doorbell.  Per frame it moves the carrier id + flat data
 * bytes; the carrier META (per-type, keyed by id) is published ONCE into a
 * shared table in the segment and reused, so a conformant carrier (id + meta +
 * data) is delivered at no per-frame meta cost (docs/design/shm-transport.md §1).
 * (The in-proc transport instead loads both peers in one process.)
 *
 * v0.1 scope (docs/design/shm-transport.md §6): INLINE carriers only (e.g.
 * can::frame, 16 bytes), SPSC, one directed channel per transport instance,
 * named POSIX semaphores (the only process-shared doorbell that works on both
 * macOS and Linux — sem_init(pshared) is ENOSYS on macOS).
 *
 * `config` selects role + channel + mode:
 *   "create:<channel>"     — creator, ONE-WAY (fire-and-forget SPSC ring):
 *                            shm_open(O_CREAT|O_EXCL) after a defensive
 *                            shm_unlink, ftruncate, mmap, init sems.
 *   "attach:<channel>"     — attacher, one-way.
 *   "create-rr:<channel>"  — creator, ROUND-TRIP: adds a second (reply) ring +
 *                            its sems, so a bound send() is synchronous and
 *                            two-way — it returns the receiver's status and
 *                            copies the (possibly mutated) carrier bytes back
 *                            over the caller's data region (the return-path
 *                            contract in transport_abi.h).  For mutable carriers
 *                            (a request whose Status/read-data is written back);
 *                            one-way is valid only for carriers with no write-
 *                            back (can::frame, sim::event broadcast).
 *   "attach-rr:<channel>"  — attacher, round-trip.
 * The reader thread starts lazily when a sink is installed (fss_shm_set_sink).
 *
 * vtable (fss/transport_abi.h):
 *   open(name)               — "<node>=<path>[@<ep>]": dlopen + fss_create the
 *                              artefact here and (if @<ep>) wire that inbound
 *                              endpoint as the receive sink; returns the real
 *                              node.  A name with no '=' is the legacy form:
 *                              register a delivery target, return a non-null
 *                              sentinel, and let the host wire the receive side
 *                              via fss_shm_set_sink().
 *   close(node)              — destroy a hosted artefact (else no-op).
 *   get_endpoint(node, name) — resolve a hosted artefact's endpoint (e.g. a
 *                              bridge's outbound socket); NULL with no artefact.
 *   bind(local, "<ch>/<ep>") — install local->send: the round-trip request/
 *                              reply fn on an -rr channel, else the one-way
 *                              slot writer.
 *   send_to("<ch>/<ep>", c)  — one-shot (round-trip or one-way, per mode).
 *
 * A receiver that does NOT host its artefact via open() (e.g. a bare C sink, or
 * a Python process that can't be dlopen'd) wires the receive side explicitly
 * via the extra exported function below.
 */
#ifndef FSS_SHM_H
#define FSS_SHM_H

#include "fss/transport_abi.h"   /* fss_transport_create / fss_transport_destroy */
#include "fss/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register the local endpoint that received carriers are delivered to.  The
 * reader thread calls sink->receive(sink->self, &carrier) for every slot it
 * pulls off the ring.  `sink` must outlive the transport.  Exported for the
 * host to wire the SHM receive side (SHM does not dlopen artefacts, so it has
 * no get_endpoint to resolve a sink from). */
FSS_EXPORT void fss_shm_set_sink(fss_transport_t *transport, fss_endpoint_t *sink);

#ifdef __cplusplus
}
#endif
#endif
