/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss/transport_abi.h — vtable for the FSS transport object.
 *
 *   transport   one of the two main FSS objects (the other is the
 *               endpoint, fss/endpoint.h).  Communicates carriers
 *               (fss/carrier.h) between endpoints.  A program
 *               uses >= 1 transport.  Wrapped per implementation
 *               (in-proc, zenoh, FMI binary, ...).
 *
 * Normative for the binary-loader (dlopen) transport family: artefacts
 * and transports built independently and loaded into one process MUST agree
 * on this ABI (struct layouts + symbol names) to interoperate.  The carrier
 * byte format (carrier.h) is normative universally — peers that share no C
 * ABI (e.g. across a wire transport) still agree on it.  A different
 * transport family may define its own in-process rendezvous, but
 * interoperates with this one only through the carrier.
 *
 * Transport ABI = open / close / get_endpoint / bind / set_sink / send_to.
 *   - bind(local, peer_locator) resolves the peer locator ONCE and installs
 *     the outbound channel on the endpoint (local->send / local->send_ctx).
 *     The peer is named at bind-time, never per-send.  Thereafter the model
 *     delivers with `local->send(local->send_ctx, carrier)` — a direct
 *     invocation of the installed callback, with no transport on the hot path.
 *   - set_sink(local) is the INBOUND DUAL of bind: it installs an
 *     already-constructed endpoint as this transport's receive sink, so that
 *     carriers arriving on the transport (a cross-process reader thread, a
 *     zenoh queryable/subscriber) are delivered by `local->receive(local->self,
 *     carrier)`.  Where bind names its peer with a string locator, set_sink
 *     cannot: the sink is a LIVE endpoint the caller already holds (constructed
 *     on a DIFFERENT transport, e.g. the agent's in-proc construction
 *     transport), and a raw endpoint pointer is not expressible as a locator.
 *     An in-proc transport whose bind already performs receive wiring
 *     (local->send = peer->receive) leaves this slot NULL; a cross-process
 *     transport (shm, zenoh) MUST implement it.  It is the receive-side
 *     counterpart the `open("name@ep")` auto-wire covers only when the
 *     transport itself constructed the artefact — set_sink is the general form
 *     for an endpoint the transport did not construct.
 *   - send_to(peer_locator, carrier) is a ONE-SHOT: resolve + deliver without
 *     installing a standing channel.  For occasional point-to-point traffic —
 *     e.g. lifecycle control pings — where a standing channel is unwarranted.
 *   - There is NO transport->send: delivery on a bound channel is the
 *     installed callback (`local->send(...)`), not a transport call.  The transport's
 *     irreducible jobs are to resolve a handle (get_endpoint) and establish a
 *     channel (bind) — both make the channel a carrier rides, so neither can
 *     itself be a carrier.
 *   - start → a sim::event{Started} carrier delivered (via a bound channel
 *     or send_to) to the fss/sim port.
 *
 * Return-path contract (the round-trip semantics).  A bound `send()` is
 * SYNCHRONOUS and two-way: it returns the peer receive's status, AND on return
 * the carrier's data region reflects any in-place mutation the peer made while
 * handling it (e.g. a TLM b_transport writing a response status / read data, a
 * config request writing its Status field back).  The in-proc transport meets
 * this for free — bind installs `local->send = peer->receive`, so the call is
 * literally the peer's receive on the same buffer (§above).  A CROSS-PROCESS
 * round-trip transport (shm reply-ring, zenoh query/reply) MUST reproduce it:
 * ferry the peer's status back, and copy the mutated data region back over the
 * caller's carrier before returning.  A ONE-WAY transport (pub/sub: zenoh
 * z_put → subscriber, the shm one-way ring) cannot honour the write-back half,
 * so it is valid ONLY for carriers with no written-back fields — immutable or
 * fan-out messages (can::frame, a sim::event broadcast).  Choosing a one-way
 * transport for a carrier whose fields are written back is a deployment error,
 * not something the ABI can catch.
 *
 * A transport is itself a loadable PLUGIN.  The host does not link any
 * transport: it dlopens a transport `.so`/`.dylib` chosen at deploy time and
 * resolves the well-known factory symbols `fss_transport_create` /
 * `fss_transport_destroy` (declared below).  The host then uses only this
 * vtable, so it is fully transport-agnostic — swapping in-proc for zenoh is a
 * config change, not a recompile.  Artefacts are in turn instantiated *by* the
 * transport via `open(name)` — the universal create path: every transport
 * dlopens + fss_create's the artefact.  Construction is ALWAYS LOCAL (the
 * placement rule): open constructs in the calling process, full stop.  A
 * transport never reaches out and builds in another process; a cross-process
 * deployment has a launcher call open in the far process, and the two processes
 * are then joined with bind (connect-to-locator), not by open.  The
 * locator is "<node>=<path>[@<inbound-endpoint>]".  So both transports and
 * artefacts are dlopen plugins against this header-only ABI; the host links
 * neither — only these headers and libdl.
 */
#ifndef FSS_TRANSPORT_ABI_H
#define FSS_TRANSPORT_ABI_H

#include "fss/carrier.h"
#include "fss/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  define FSS_EXPORT __declspec(dllexport)
#else
#  define FSS_EXPORT __attribute__((visibility("default")))
#endif

/* Return codes.  POSIX-shaped (0 = OK, non-zero = reason).  Carriers are
 * atomic messages — byte-count semantics don't apply, so this is the
 * mq_send(3) shape, not the send(2) one.  A delivered carrier returns
 * whatever the peer's receive returned.  FSS_SEND_UNBOUND is also returned
 * by bind()/send_to() when the locator does not resolve. */
enum {
    FSS_SEND_OK          = 0,
    FSS_SEND_UNBOUND     = 1,   /* no bound channel, or locator unresolved */
    FSS_SEND_NO_RECEIVER = 2,   /* resolved peer has null receive */
    /* future: FSS_SEND_QUEUE_FULL, FSS_SEND_DISCONNECTED, ... */
};

typedef struct fss_transport fss_transport_t;
struct fss_transport {
    void *self;
    /* open(name): the universal "instantiate + connect a node here" verb.  A
     * transport brings an artefact to life by dlopen + fss_create (artefact_abi.h)
     * and returns its node handle.  Construction is ALWAYS LOCAL (the placement
     * rule): open builds in the CALLING process, whichever process that is (the
     * host's for an in-proc deployment, the receiver's own process for a
     * cross-process shm/zenoh deployment where a launcher runs open there).  No
     * transport reaches across a process boundary to construct; that reach is
     * bind's job.  `name` is a locator
     * "<node>=<path>[@<inbound-endpoint>]": the optional @<ep> names the inbound
     * endpoint to wire as the transport's receive sink (the "connect" half).
     * The leading grammar is transport-common; the FSS spec will fix the full
     * form (likely a hierarchical path or URI-shape).  A cross-process transport
     * may also accept a bare name (no '=') and let the host wire the receive
     * side via a transport-specific set_sink — a back-compat convenience, not
     * the normative path. */
    fss_node_t     *(*open)        (void *self, const char *name);
    void            (*close)       (void *self, fss_node_t *node);
    fss_endpoint_t *(*get_endpoint)(void *self, fss_node_t *node,
                                    const char *endpoint_name);
    /* bind(local, peer_locator): resolve peer_locator once and install the
     * outbound channel on `local` (local->send / local->send_ctx).  Returns
     * FSS_SEND_OK (0), or FSS_SEND_UNBOUND (1) if the locator did not resolve.
     * Delivery thereafter is local->send(local->send_ctx, carrier) — no transport call. */
    int             (*bind)        (void *self, fss_endpoint_t *local,
                                    const char *peer_locator);
    /* set_sink(local): install `local` as this transport's inbound receive
     * sink — the dual of bind (transport_abi.h §above).  Carriers arriving on
     * the transport are delivered via local->receive(local->self, carrier).
     * The sink is a live endpoint pointer, not a locator, precisely because it
     * was (in general) constructed on a DIFFERENT transport.  A cross-process
     * transport (shm/zenoh) MUST implement this; an in-proc transport whose
     * bind already wires receive MAY leave it NULL.  The host must check for
     * NULL before calling. */
    void            (*set_sink)    (void *self, fss_endpoint_t *local);
    /* send_to(peer_locator, carrier): one-shot resolve + deliver, no standing
     * channel installed (nothing bound, nothing to mutate).  Returns the peer
     * receive's status, or FSS_SEND_UNBOUND if the locator did not resolve. */
    int             (*send_to)     (void *self, const char *peer_locator,
                                    fss_carrier_t *carrier);
};

/* Transport-plugin factory symbols.  A transport `.so`/`.dylib` MUST export
 * these; the host dlopens the plugin and resolves them by name.  `config` is
 * a transport-defined opaque string (may be NULL).  `destroy` tears the
 * transport down (closing any nodes it opened). */
FSS_EXPORT fss_transport_t *fss_transport_create (const char *config);
FSS_EXPORT void             fss_transport_destroy(fss_transport_t *transport);

/* fss_transport_name(): the transport's own short, stable name — the token by
 * which a deployment selects it (a `control::Transport` field in the topology
 * carrier, an entry in a name->plugin registry).  Lowercase, no path and no
 * file extension (e.g. "inproc", "shm", "zenoh"); a loader that resolves a name
 * to a plugin file (say `libfss_<name>.so`) MUST be able to confirm the loaded
 * plugin by matching this against the requested name.  A plugin MUST export it,
 * and it MUST be constant for the life of the process (independent of any
 * create() config). */
FSS_EXPORT const char      *fss_transport_name   (void);


#ifdef __cplusplus
}
#endif
#endif
