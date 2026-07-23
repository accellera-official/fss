/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss_zenoh.h — network / cross-host FSS transport plugin (v0.1).
 *
 * A loadable transport PLUGIN: exports the well-known factory symbols
 * `fss_transport_create` / `fss_transport_destroy` (fss/transport_abi.h), which
 * a host resolves after dlopening this module.  Like the SHM transport (and
 * unlike in-proc), zenoh does NOT dlopen artefacts — it bridges peers over a
 * zenoh session, carrying only atom BYTES across the boundary.  Where SHM is
 * the same-machine fast path, zenoh is the network / cross-host path (see
 * docs/design/zenoh-transport.md).
 *
 * Two carrier-flow shapes, matched to two zenoh primitives:
 *   - REQUEST/REPLY (default): a bound send() is synchronous and two-way — it
 *     z_get()s the peer's queryable, blocks for the reply, and copies the
 *     (possibly mutated) bytes + status back over the caller's carrier (the
 *     return-path contract in transport_abi.h).  For MUTABLE carriers (a txn
 *     whose Status/read-data is written back).
 *   - PUB/SUB (one-way): send() is a fire-and-forget z_put(); the receive side
 *     is a subscriber.  For IMMUTABLE / fan-out carriers (can::frame, a
 *     sim::event broadcast) — no write-back.
 *
 * `config` is a ';'-separated option string:
 *   "key=<prefix>"   — this node's key-expression prefix (zenoh-key-compatible
 *                      <node>/<endpoint>, per docs/design/binding-and-phases.md).
 *   "mode=<peer|client>" — zenoh session mode (default: peer).
 *   "pubsub"         — select the one-way pub/sub shape (default: request/reply).
 * e.g. "key=fss/spi;mode=peer".
 *
 * vtable (fss/transport_abi.h):
 *   open(name)               — "<node>=<path>[@<ep>]": dlopen + fss_create the
 *                              artefact on this host and (if @<ep>) wire that
 *                              inbound endpoint as the receive sink (declaring
 *                              the queryable/subscriber); returns the real node.
 *                              A name with no '=' is the legacy sentinel form
 *                              (host wires the sink via fss_zenoh_set_sink).
 *   close(node)              — destroy a hosted artefact (else no-op).
 *   get_endpoint(node, name) — resolve a hosted artefact's endpoint; NULL with
 *                              no artefact.
 *   bind(local, "<key>")     — install local->send: the z_get request/reply fn
 *                              (default) or the z_put publish fn (pubsub).
 *   send_to("<key>", c)      — one-shot request/reply or publish, per mode.
 *
 * Wire framing (both peers agree on this; the carrier byte format is the only
 * cross-ABI contract — see fss/carrier.h):
 *   request payload = [carrier_id : u64 LE][data bytes ...]
 *   reply   payload = [status     : i32 LE][data bytes ...]
 */
#ifndef FSS_ZENOH_H
#define FSS_ZENOH_H

#include "fss/transport_abi.h"   /* fss_transport_create / fss_transport_destroy */
#include "fss/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register the local endpoint that received carriers are delivered to, and
 * declare the zenoh queryable (request/reply) or subscriber (pub/sub) on this
 * node's key prefix.  The handler reconstructs a flat fss_carrier_t pointing
 * into the received payload, calls sink->receive, and (request/reply) replies
 * with the mutated bytes + status.  `sink` must outlive the transport. */
FSS_EXPORT void fss_zenoh_set_sink(fss_transport_t *transport, fss_endpoint_t *sink);

#ifdef __cplusplus
}
#endif
#endif
