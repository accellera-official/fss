/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * zenoh.c — network / cross-host FSS transport plugin (fss/transport_abi.h),
 * built on eclipse-zenoh/zenoh-c.  See fss_zenoh.h for the public contract and
 * docs/design/zenoh-transport.md for the design.
 *
 * Two carrier-flow shapes (selected at create from `config`):
 *   - request/reply (default): bind() installs a z_get-based send that blocks
 *     for the peer's reply and copies the mutated bytes + status back over the
 *     caller's carrier — the cross-process return-path contract.  The receive
 *     side is a z_queryable whose handler delivers to the sink then replies.
 *   - pub/sub (one-way): bind() installs a z_put-based send (fire-and-forget);
 *     the receive side is a z_subscriber.  For carriers with no write-back.
 *
 * Only atom BYTES cross the boundary.  Wire framing (see zenoh.h):
 *   request payload = [carrier_id : u64 LE][data ...]
 *   reply   payload = [status     : i32 LE][data ...]
 */
#include "fss_zenoh.h"

#include "fss/carrier.h"
#include "fss/endpoint.h"
#include "fss/c/wire.h"      /* generic pointer-inlining serializer */
#include "fss/c/meta.h"      /* fss_meta_flatten: drop non_serializable atoms + re-hash */

#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zenoh.h>

/* ── one zenoh session per PROCESS ────────────────────────────────────────────
 * zenoh wedges past a handful of concurrent z_open()s, so all the per-channel
 * transports in a process SHARE ONE session.  zenoh already multiplexes by
 * key-expression — each transport declares its own queryable/subscriber with its
 * own key + callback context — so N keyed views over one session route
 * independently with no extra code.  The first fss_transport_create() in the
 * process opens the session (with its config's listen/connect); the rest reuse it
 * (every channel in a process carries the SAME rendezvous connectivity, so the
 * open is order-insensitive).  Refcounted: the session closes on the last destroy.
 * Artefacts never see any of this — they only touch endpoints. */
static z_owned_session_t g_session;
static int               g_refcount     = 0;
static int               g_session_open = 0;
static pthread_mutex_t   g_session_lock = PTHREAD_MUTEX_INITIALIZER;

/* ── artefact ABI (fss/artefact_abi.h) ────────────────────────────────────── */
/* open("<node>=<path>[@<inbound-endpoint>]") constructs an artefact LOCALLY
 * (dlopen + fss_create IN THIS PROCESS) and wires its inbound endpoint as the
 * receive sink — the universal "a transport instantiates the artefact" path
 * (transport_abi.h / artefact_abi.h).  Construction is always local (the
 * placement rule: a transport can only construct-here, never reach out and
 * build in another process); a peer in another process is reached with bind, not
 * open.  Only atom BYTES cross the zenoh session; the hosted artefact runs in
 * this process. */
typedef fss_node_t     *(*fss_create_fn)      (fss_transport_t *, const char *);
typedef void            (*fss_destroy_fn)     (fss_node_t *);
typedef fss_endpoint_t *(*fss_get_endpoint_fn)(fss_node_t *, const char *);

/* ── wire framing ─────────────────────────────────────────────────────────── */
/*
 * A request frame carries enough for the peer to reconstruct the carrier — id,
 * meta (so the receiver can deserialize generically), and the payload:
 *
 *   [u64 id][u32 meta_len][meta bytes][u32 payload_len][payload bytes]
 *
 * For a self-contained carrier the payload is the flat data region verbatim.
 * For a pointer-carrier (fss:local-ptr fields, e.g. TLM txn::Data) the payload
 * is the serialized wire form (fss_carrier_serialize), inlining the pointed-to
 * bytes.  The receiver picks the path from its own fss_carrier_has_pointers on
 * the meta — no flag needed.  The reply frame is the same shape carrying the
 * (mutated) carrier back: [u32 status][u32 payload_len][payload].
 */
#define MAX_DATA  4096u
#define MAX_META  4096u
#define MAX_FRAME (8u + 4u + MAX_META + 4u + 2u * MAX_DATA + 64u)

/* Little-endian put/get into a byte buffer at *off, bounded by cap. */
static int fput(uint8_t *b, size_t *off, size_t cap, const void *src, size_t n) {
    if (*off + n > cap) return 0;
    memcpy(b + *off, src, n); *off += n; return 1;
}
static int fput32(uint8_t *b, size_t *off, size_t cap, uint32_t v) {
    uint8_t t[4] = { (uint8_t)v, (uint8_t)(v>>8), (uint8_t)(v>>16), (uint8_t)(v>>24) };
    return fput(b, off, cap, t, 4);
}
static int fget(const uint8_t *b, size_t *off, size_t len, void *dst, size_t n) {
    if (*off + n > len) return 0;
    memcpy(dst, b + *off, n); *off += n; return 1;
}
static int fget32(const uint8_t *b, size_t *off, size_t len, uint32_t *v) {
    uint8_t t[4];
    if (!fget(b, off, len, t, 4)) return 0;
    *v = (uint32_t)t[0] | ((uint32_t)t[1]<<8) | ((uint32_t)t[2]<<16) | ((uint32_t)t[3]<<24);
    return 1;
}

/* Serialize a carrier's payload (region verbatim, or wire form if it has
 * pointer fields) into `out`.  Returns payload length or -1. */
static long frame_payload(const fss_carrier_t *c, uint8_t *out, size_t cap) {
    if (c->meta_ptr && fss_carrier_has_pointers(c->meta_ptr, c->meta_size)) {
        return fss_carrier_serialize(c->meta_ptr, c->meta_size, c, out, cap);
    }
    if (c->data_size > cap) return -1;
    if (c->data_size && c->data_ptr) memcpy(out, c->data_ptr, c->data_size);
    return (long)c->data_size;
}

/* Build a request/publish frame: [u64 id][u32 meta_len][meta][u32 plen][payload].
 *
 * Crossing a boundary FLATTENS the carrier: every non_serializable atom
 * (core::TypeId — the live-object marker) is dropped and the meta re-hashed, so
 * the wire carries the FLAT id + FLAT meta, never the live id.  This is what
 * stops a receiver from seeing the live id, taking the zero-copy fast path, and
 * casting deserialised flat bytes as a live object.  The payload is serialised
 * by walking the carrier's OWN (live) meta — its real offsets + local-ptr fields
 * describe data_ptr — while the transmitted meta is the flat one (same offsets,
 * marker dropped), which the receiver walks.  Returns frame length or -1. */
static long build_frame(const fss_carrier_t *c, uint8_t *buf, size_t cap) {
    size_t off = 0;
    uint64_t flat_id = c->id;
    uint8_t  flat_meta[MAX_META];
    size_t   flat_meta_len = 0;
    if (c->meta_ptr && c->meta_size) {
        long fl = fss_meta_flatten(c->meta_ptr, c->meta_size,
                                   flat_meta, sizeof(flat_meta), &flat_id);
        if (fl < 0) return -1;
        flat_meta_len = (size_t)fl;
    }
    if (!fput(buf, &off, cap, &flat_id, 8)) return -1;
    if (!fput32(buf, &off, cap, (uint32_t)flat_meta_len)) return -1;
    if (flat_meta_len && !fput(buf, &off, cap, flat_meta, flat_meta_len)) return -1;
    long pl = frame_payload(c, buf + off + 4, cap - off - 4);
    if (pl < 0) return -1;
    if (!fput32(buf, &off, cap, (uint32_t)pl)) return -1;
    off += (size_t)pl;
    return (long)off;
}

/* ── per-transport state ──────────────────────────────────────────────────── */

typedef struct {
    fss_transport_t   transport;

    /* The zenoh session is process-global (g_session); a view never owns one. */
    int               pubsub;            /* 1 = one-way pub/sub; 0 = request/reply */

    char              key_prefix[256];   /* this node's key expression */

    fss_endpoint_t   *sink;              /* receive delivery target (set_sink) */
    z_owned_queryable_t  queryable;      /* request/reply receive side */
    z_owned_subscriber_t subscriber;     /* pub/sub receive side */
    int               recv_declared;

    fss_node_t       *open_sentinel;

    /* Hosted artefact (open("<node>=<path>[@<ep>]")); all NULL when open() took
     * the legacy sentinel form or a bare endpoint was wired via set_sink. */
    void                *art_dl;
    fss_destroy_fn       art_destroy;
    fss_get_endpoint_fn  art_get_endpoint;
    fss_node_t          *art_node;
} zenoh_state;

/* A non-null, non-dereferenced sentinel returned by open(): zenoh does not load
 * artefacts, so there is no real node behind a "node" handle. */
static int g_open_sentinel;

/* ── outbound: request/reply (z_get) ──────────────────────────────────────── */

/* Installed as local->send by bind() for a request/reply channel.  Serialise
 * the carrier, z_get the peer's queryable (peer key captured at bind in
 * send_ctx's key), block on a fifo reply channel, copy the reply's mutated
 * bytes + status back over the caller's carrier, return the status. */
typedef struct {
    zenoh_state *s;
    char         peer_key[256];
} query_channel;

static int zenoh_query_send(void *send_ctx, fss_carrier_t *carrier)
{
    query_channel *ch = (query_channel *)send_ctx;
    zenoh_state   *s  = ch->s;
    if (!carrier) return FSS_SEND_NO_RECEIVER;
    if (carrier->data_size > MAX_DATA || carrier->meta_size > MAX_META) return 3;

    /* Frame the request, flattening the carrier to its wire (flat) form. */
    uint8_t buf[MAX_FRAME];
    long frame_len = build_frame(carrier, buf, sizeof(buf));
    if (frame_len < 0) return 3;
    size_t off = (size_t)frame_len;

    z_view_keyexpr_t ke;
    if (z_view_keyexpr_from_str(&ke, ch->peer_key) < 0)
        return FSS_SEND_UNBOUND;

    z_owned_bytes_t payload;
    z_bytes_copy_from_buf(&payload, buf, off);

    /* A capacity-1 fifo channel collects the (single) reply synchronously. */
    z_owned_closure_reply_t closure;
    z_owned_fifo_handler_reply_t handler;
    z_fifo_channel_reply_new(&closure, &handler, 1);

    z_get_options_t opts;
    z_get_options_default(&opts);
    opts.payload = z_move(payload);
    /* NB: do NOT shorten opts.timeout_ms here.  z_get already self-bounds (zenoh's
     * default query timeout, ~10 s) so a dead-peer query can't hang forever — and
     * the startup readiness barrier (ts_confirm) RETRIES the first window until OK,
     * so a too-short timeout makes a merely-slow (loaded) reply look like a dead
     * peer and the clock never confirms → federation stalls.  The default is long
     * enough for a loaded live reply and short enough to bound teardown. */

    if (z_get(z_loan(g_session), z_loan(ke), "", z_move(closure), &opts) < 0) {
        z_drop(z_move(handler));
        return FSS_SEND_UNBOUND;
    }

    int rc = FSS_SEND_NO_RECEIVER;
    z_owned_reply_t reply;
    if (z_recv(z_loan(handler), &reply) == Z_OK) {
        if (z_reply_is_ok(z_loan(reply))) {
            const z_loaned_sample_t *sample = z_reply_ok(z_loan(reply));
            z_owned_slice_t slice;
            if (z_bytes_to_slice(z_sample_payload(sample), &slice) == 0) {
                const uint8_t *rb = z_slice_data(z_loan(slice));
                size_t         rn = z_slice_len(z_loan(slice));
                /* Reply frame: [status][payload_len][payload]. */
                size_t roff = 0;
                uint32_t status = 0, plen = 0;
                if (fget32(rb, &roff, rn, &status) && fget32(rb, &roff, rn, &plen) &&
                    roff + plen <= rn) {
                    const uint8_t *pp = rb + roff;
                    if (carrier->meta_ptr &&
                        fss_carrier_has_pointers(carrier->meta_ptr, carrier->meta_size)) {
                        /* Pointer-carrier: overlay scalars + write read-data back
                         * into the caller's payload buffer (in place). */
                        fss_carrier_apply_reply(carrier->meta_ptr, carrier->meta_size,
                                                carrier, pp, plen);
                    } else if (carrier->data_ptr && carrier->data_size) {
                        size_t dn = plen < carrier->data_size ? plen : carrier->data_size;
                        memcpy(carrier->data_ptr, pp, dn);
                    }
                    rc = (int)status;
                }
                z_drop(z_move(slice));
            }
        }
        z_drop(z_move(reply));
    }
    z_drop(z_move(handler));
    return rc;
}

/* ── outbound: pub/sub (z_put) ────────────────────────────────────────────── */

static int zenoh_put_send(void *send_ctx, fss_carrier_t *carrier)
{
    query_channel *ch = (query_channel *)send_ctx;
    zenoh_state   *s  = ch->s;
    if (!carrier) return FSS_SEND_NO_RECEIVER;
    if (carrier->data_size > MAX_DATA || carrier->meta_size > MAX_META) return 3;

    uint8_t buf[MAX_FRAME];
    long frame_len = build_frame(carrier, buf, sizeof(buf));
    if (frame_len < 0) return 3;
    size_t off = (size_t)frame_len;

    z_view_keyexpr_t ke;
    if (z_view_keyexpr_from_str(&ke, ch->peer_key) < 0)
        return FSS_SEND_UNBOUND;

    z_owned_bytes_t payload;
    z_bytes_copy_from_buf(&payload, buf, off);

    z_put_options_t opts;
    z_put_options_default(&opts);
    if (z_put(z_loan(g_session), z_loan(ke), z_move(payload), &opts) < 0)
        return FSS_SEND_UNBOUND;
    return FSS_SEND_OK;   /* fire-and-forget: no peer status */
}

/* ── inbound: decode a request frame into a deliverable carrier ───────────── *
 *
 * Parses [id][meta_len][meta][payload_len][payload] from `pb`.  Fills `c` with
 * an in-process carrier whose data_ptr is `region` (the payload deserialized if
 * the meta has pointer fields — inlined bytes laid into `scratch` — else the
 * payload copied verbatim).  meta_buf holds the carried meta.  Returns 1 on
 * success, 0 on malformed input. */
static int decode_request(const uint8_t *pb, size_t pn,
                          fss_carrier_t *c,
                          uint8_t *region, size_t region_cap,
                          uint8_t *scratch, size_t scratch_cap,
                          uint8_t *meta_buf, size_t meta_cap) {
    size_t off = 0;
    uint64_t id = 0;
    uint32_t meta_len = 0, payload_len = 0;
    if (!fget(pb, &off, pn, &id, 8)) return 0;
    if (!fget32(pb, &off, pn, &meta_len)) return 0;
    if (meta_len > meta_cap || off + meta_len > pn) return 0;
    memcpy(meta_buf, pb + off, meta_len); off += meta_len;
    if (!fget32(pb, &off, pn, &payload_len)) return 0;
    if (off + payload_len > pn) return 0;
    const uint8_t *pp = pb + off;

    c->id = id;
    c->meta_ptr = meta_len ? meta_buf : NULL;
    c->meta_size = meta_len;
    c->data_ptr = region;

    if (meta_len && fss_carrier_has_pointers(meta_buf, meta_len)) {
        long rn = fss_carrier_deserialize(meta_buf, meta_len, pp, payload_len,
                                          region, region_cap, scratch, scratch_cap);
        if (rn < 0) return 0;
        c->data_size = (uint64_t)rn;
    } else {
        if (payload_len > region_cap) return 0;
        memcpy(region, pp, payload_len);
        c->data_size = payload_len;
    }
    return 1;
}

/* ── inbound: queryable handler (request/reply receive side) ──────────────── */

/* Decode the request frame, deliver the carrier to the sink (which may mutate
 * it in place — e.g. a TLM b_transport writing Status + read data), then reply
 * with [status][payload_len][re-serialized carrier].  Runs on a zenoh thread. */
static void query_handler(z_loaned_query_t *query, void *context)
{
    zenoh_state *s = (zenoh_state *)context;

    const z_loaned_bytes_t *payload = z_query_payload(query);
    if (!payload) return;
    z_owned_slice_t slice;
    if (z_bytes_to_slice(payload, &slice) != 0) return;
    const uint8_t *pb = z_slice_data(z_loan(slice));
    size_t         pn = z_slice_len(z_loan(slice));

    uint8_t region[MAX_DATA], scratch[MAX_DATA], meta_buf[MAX_META];
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    int ok = decode_request(pb, pn, &c, region, sizeof(region),
                            scratch, sizeof(scratch), meta_buf, sizeof(meta_buf));
    z_drop(z_move(slice));
    if (!ok) return;

    int32_t status = FSS_SEND_NO_RECEIVER;
    if (s->sink && s->sink->receive)
        status = (int32_t)s->sink->receive(s->sink->self, &c);

    /* Frame the reply: [status][payload_len][re-serialized (mutated) carrier]. */
    uint8_t rbuf[MAX_FRAME];
    size_t roff = 0;
    fput32(rbuf, &roff, sizeof(rbuf), (uint32_t)status);
    long pl = frame_payload(&c, rbuf + roff + 4, sizeof(rbuf) - roff - 4);
    if (pl < 0) return;
    fput32(rbuf, &roff, sizeof(rbuf), (uint32_t)pl);
    roff += (size_t)pl;

    z_owned_bytes_t reply_payload;
    z_bytes_copy_from_buf(&reply_payload, rbuf, roff);

    z_query_reply_options_t opts;
    z_query_reply_options_default(&opts);
    z_query_reply(query, z_query_keyexpr(query), z_move(reply_payload), &opts);
}

/* ── inbound: subscriber handler (pub/sub receive side) ───────────────────── */

static void sample_handler(z_loaned_sample_t *sample, void *context)
{
    zenoh_state *s = (zenoh_state *)context;

    const z_loaned_bytes_t *payload = z_sample_payload(sample);
    if (!payload) return;
    z_owned_slice_t slice;
    if (z_bytes_to_slice(payload, &slice) != 0) return;
    const uint8_t *pb = z_slice_data(z_loan(slice));
    size_t         pn = z_slice_len(z_loan(slice));

    uint8_t region[MAX_DATA], scratch[MAX_DATA], meta_buf[MAX_META];
    fss_carrier_t c;
    memset(&c, 0, sizeof(c));
    int ok = decode_request(pb, pn, &c, region, sizeof(region),
                            scratch, sizeof(scratch), meta_buf, sizeof(meta_buf));
    if (ok && s->sink && s->sink->receive)
        s->sink->receive(s->sink->self, &c);   /* one-way: status discarded */
    z_drop(z_move(slice));
}

/* ── vtable ───────────────────────────────────────────────────────────────── */

/* Register the receive delivery target and declare this node's queryable
 * (request/reply) or subscriber (pub/sub) on its key prefix.  Shared by
 * fss_zenoh_set_sink and open()'s auto-wire.  Idempotent on recv_declared. */
static void zenoh_install_sink(zenoh_state *s, fss_endpoint_t *sink)
{
    s->sink = sink;
    if (!sink || !g_session_open || s->recv_declared) return;

    z_view_keyexpr_t ke;
    if (z_view_keyexpr_from_str(&ke, s->key_prefix) < 0) {
        fprintf(stderr, "fss_zenoh: bad key prefix '%s'\n", s->key_prefix);
        return;
    }

    if (s->pubsub) {
        z_owned_closure_sample_t closure;
        z_closure(&closure, sample_handler, NULL, s);
        if (z_declare_subscriber(z_loan(g_session), &s->subscriber,
                                 z_loan(ke), z_move(closure), NULL) < 0) {
            fprintf(stderr, "fss_zenoh: declare_subscriber failed\n");
            return;
        }
    } else {
        z_owned_closure_query_t closure;
        z_closure(&closure, query_handler, NULL, s);
        if (z_declare_queryable(z_loan(g_session), &s->queryable,
                                z_loan(ke), z_move(closure), NULL) < 0) {
            fprintf(stderr, "fss_zenoh: declare_queryable failed\n");
            return;
        }
    }
    s->recv_declared = 1;
}

/* open(name): the universal "instantiate + connect a node here" verb
 * (transport_abi.h).  "<node>=<path>[@<ep>]" dlopens + fss_create's the artefact
 * on this host and (if @<ep>) wires that inbound endpoint as the receive sink
 * (declaring the queryable/subscriber); returns the real node so get_endpoint
 * can resolve its other endpoints.  A name with no '=' is the legacy sentinel
 * form (host wires the receive side via fss_zenoh_set_sink). */
static fss_node_t *zenoh_open_vt(void *self, const char *name)
{
    zenoh_state *s = (zenoh_state *)self;

    const char *eq = name ? strchr(name, '=') : NULL;
    if (!eq) {
        s->open_sentinel = (fss_node_t *)&g_open_sentinel;
        return s->open_sentinel;
    }
    if (s->art_node) {
        fprintf(stderr, "fss_zenoh: open: an artefact is already hosted\n");
        return NULL;
    }

    /* Parse "<node>=<path>[@<inbound-endpoint>]". */
    char node_name[128], path[512], inbound[128];
    size_t nlen = (size_t)(eq - name);
    if (nlen == 0 || nlen >= sizeof(node_name)) {
        fprintf(stderr, "fss_zenoh: open: bad node name in '%s'\n", name);
        return NULL;
    }
    memcpy(node_name, name, nlen);
    node_name[nlen] = '\0';

    const char *rest = eq + 1;
    const char *at   = strchr(rest, '@');
    inbound[0] = '\0';
    if (at) {
        size_t plen = (size_t)(at - rest);
        if (plen >= sizeof(path)) return NULL;
        memcpy(path, rest, plen);
        path[plen] = '\0';
        snprintf(inbound, sizeof(inbound), "%s", at + 1);
    } else {
        snprintf(path, sizeof(path), "%s", rest);
    }

    void *dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!dl) {
        fprintf(stderr, "fss_zenoh: open: dlopen %s: %s\n", path, dlerror());
        return NULL;
    }
    fss_create_fn       create_fn  = (fss_create_fn)      dlsym(dl, "fss_create");
    fss_destroy_fn      destroy_fn = (fss_destroy_fn)     dlsym(dl, "fss_destroy");
    fss_get_endpoint_fn get_ep_fn  = (fss_get_endpoint_fn)dlsym(dl, "fss_get_endpoint");
    if (!create_fn || !destroy_fn || !get_ep_fn) {
        fprintf(stderr, "fss_zenoh: open: dlsym on %s: %s\n", path, dlerror());
        dlclose(dl);
        return NULL;
    }
    fss_node_t *node = create_fn(&s->transport, node_name);
    if (!node) {
        fprintf(stderr, "fss_zenoh: open: fss_create failed for '%s'\n", node_name);
        dlclose(dl);
        return NULL;
    }

    s->art_dl           = dl;
    s->art_destroy      = destroy_fn;
    s->art_get_endpoint = get_ep_fn;
    s->art_node         = node;

    if (inbound[0]) {
        fss_endpoint_t *ep = get_ep_fn(node, inbound);
        if (!ep) {
            fprintf(stderr, "fss_zenoh: open: artefact '%s' has no endpoint '%s'\n",
                    node_name, inbound);
            destroy_fn(node);
            dlclose(dl);
            s->art_dl = NULL; s->art_destroy = NULL;
            s->art_get_endpoint = NULL; s->art_node = NULL;
            return NULL;
        }
        zenoh_install_sink(s, ep);
    }
    return node;
}

static void zenoh_close_vt(void *self, fss_node_t *node)
{
    zenoh_state *s = (zenoh_state *)self;
    if (s->art_node && node == s->art_node) {
        if (s->art_destroy) s->art_destroy(node);
        if (s->art_dl)      dlclose(s->art_dl);
        s->art_node = NULL; s->art_dl = NULL;
        s->art_destroy = NULL; s->art_get_endpoint = NULL;
    }
}

static fss_endpoint_t *zenoh_get_endpoint_vt(void *self, fss_node_t *node,
                                             const char *endpoint_name)
{
    zenoh_state *s = (zenoh_state *)self;
    if (s->art_node && node == s->art_node && s->art_get_endpoint)
        return s->art_get_endpoint(node, endpoint_name);
    return NULL;   /* no hosted artefact; sink wired via fss_zenoh_set_sink */
}

/* bind(local, peer_key): install the send fn (request/reply or publish) with a
 * channel capturing the peer's key expression.  The query_channel is owned by
 * the endpoint's send_ctx and freed when the transport is destroyed (tracked in
 * a small fixed table). */
#define MAX_CHANNELS 64
static int zenoh_bind_vt(void *self, fss_endpoint_t *local, const char *peer_locator)
{
    zenoh_state *s = (zenoh_state *)self;
    if (!local || !peer_locator) return FSS_SEND_UNBOUND;
    if (!g_session_open) return FSS_SEND_UNBOUND;

    query_channel *ch = (query_channel *)calloc(1, sizeof(query_channel));
    if (!ch) return FSS_SEND_UNBOUND;
    ch->s = s;
    snprintf(ch->peer_key, sizeof(ch->peer_key), "%s", peer_locator);

    local->send     = s->pubsub ? zenoh_put_send : zenoh_query_send;
    local->send_ctx = ch;
    return FSS_SEND_OK;
}

static int zenoh_send_to_vt(void *self, const char *peer_locator, fss_carrier_t *carrier)
{
    zenoh_state *s = (zenoh_state *)self;
    if (!peer_locator) return FSS_SEND_UNBOUND;
    query_channel ch;
    ch.s = s;
    snprintf(ch.peer_key, sizeof(ch.peer_key), "%s", peer_locator);
    return s->pubsub ? zenoh_put_send(&ch, carrier) : zenoh_query_send(&ch, carrier);
}

/* set_sink(self, local): the vtable inbound-install verb (transport_abi.h).
 * Same effect as the fss_zenoh_set_sink symbol below, reached through the
 * standard vtable so a host needs no per-transport symbol name. */
static void zenoh_set_sink_vt(void *self, fss_endpoint_t *local)
{
    zenoh_install_sink((zenoh_state *)self, local);
}

/* ── public extra symbol ──────────────────────────────────────────────────── */

FSS_EXPORT void fss_zenoh_set_sink(fss_transport_t *transport, fss_endpoint_t *sink)
{
    if (!transport) return;
    zenoh_install_sink((zenoh_state *)transport->self, sink);
}

/* ── config parsing ───────────────────────────────────────────────────────── */

/* Parse the ';'-separated config into key prefix + session mode + pubsub flag
 * + zenoh endpoints.  Recognised tokens:
 *   "key=<prefix>"          this node's key-expression prefix.
 *   "mode=<peer|client>"    zenoh session mode.
 *   "pubsub"                select the one-way pub/sub shape.
 *   "listen=<endpoint>"     a zenoh listen endpoint (e.g. tcp/127.0.0.1:7789).
 *   "connect=<endpoint>"    a zenoh connect endpoint.
 * Giving an explicit listen/connect endpoint also disables multicast scouting,
 * so two same-host peers rendezvous deterministically over that endpoint rather
 * than relying on (often-blocked) multicast discovery. */
static void parse_config(zenoh_state *s, const char *config, z_owned_config_t *zc)
{
    z_config_default(zc);
    s->pubsub = 0;
    s->key_prefix[0] = '\0';
    if (!config) return;

    char  tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", config);
    char *save = NULL;
    int   explicit_endpoint = 0;
    for (char *tok = strtok_r(tmp, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
        if (strncmp(tok, "key=", 4) == 0) {
            snprintf(s->key_prefix, sizeof(s->key_prefix), "%s", tok + 4);
        } else if (strncmp(tok, "mode=", 5) == 0) {
            char modeval[64];
            snprintf(modeval, sizeof(modeval), "\"%s\"", tok + 5);
            zc_config_insert_json5(z_loan_mut(*zc), "mode", modeval);
        } else if (strcmp(tok, "pubsub") == 0) {
            s->pubsub = 1;
        } else if (strncmp(tok, "listen=", 7) == 0) {
            char v[256];
            snprintf(v, sizeof(v), "[\"%s\"]", tok + 7);
            zc_config_insert_json5(z_loan_mut(*zc), "listen/endpoints", v);
            explicit_endpoint = 1;
        } else if (strncmp(tok, "connect=", 8) == 0) {
            char v[256];
            snprintf(v, sizeof(v), "[\"%s\"]", tok + 8);
            zc_config_insert_json5(z_loan_mut(*zc), "connect/endpoints", v);
            explicit_endpoint = 1;
        }
    }
    if (explicit_endpoint)
        zc_config_insert_json5(z_loan_mut(*zc), "scouting/multicast/enabled", "false");
}

/* ── factory ──────────────────────────────────────────────────────────────── */

FSS_EXPORT const char *fss_transport_name(void) { return "zenoh"; }

FSS_EXPORT fss_transport_t *fss_transport_create(const char *config)
{
    zenoh_state *s = (zenoh_state *)calloc(1, sizeof(zenoh_state));
    if (!s) return NULL;

    z_owned_config_t zc;
    parse_config(s, config, &zc);   /* fills s->key_prefix / s->pubsub (per view); zc is session-level */

    /* Open the process session ONCE (first create wins); every later create in the
     * process reuses it and discards its own config — all channels in a process
     * carry the SAME rendezvous connectivity, so this is order-insensitive. */
    pthread_mutex_lock(&g_session_lock);
    if (g_refcount == 0) {
        z_result_t zr = z_open(&g_session, z_move(zc), NULL);
        if (zr < 0) {
            fprintf(stderr, "fss_zenoh: z_open failed (z_result=%d)\n", (int)zr);
            pthread_mutex_unlock(&g_session_lock);
            free(s);
            return NULL;
        }
        g_session_open = 1;
    } else {
        z_drop(z_move(zc));   /* session already open — this view just adds keyed entities */
    }
    g_refcount++;
    pthread_mutex_unlock(&g_session_lock);

    s->transport.self         = s;
    s->transport.open         = zenoh_open_vt;
    s->transport.close        = zenoh_close_vt;
    s->transport.get_endpoint = zenoh_get_endpoint_vt;
    s->transport.bind         = zenoh_bind_vt;
    s->transport.set_sink     = zenoh_set_sink_vt;
    s->transport.send_to      = zenoh_send_to_vt;
    return &s->transport;
}

FSS_EXPORT void fss_transport_destroy(fss_transport_t *transport)
{
    if (!transport) return;
    zenoh_state *s = (zenoh_state *)transport->self;

    if (s->recv_declared) {
        if (s->pubsub) z_drop(z_move(s->subscriber));
        else           z_drop(z_move(s->queryable));
    }
    /* Tear down a hosted artefact (open("<node>=<path>[@<ep>]")); the receive
     * side is dropped above, so no handler can be calling into it. */
    if (s->art_node) {
        if (s->art_destroy) s->art_destroy(s->art_node);
        if (s->art_dl)      dlclose(s->art_dl);
    }
    /* This view's recv side is dropped (joining its handlers); close the shared
     * process session only when the LAST view goes away. */
    pthread_mutex_lock(&g_session_lock);
    if (g_refcount > 0 && --g_refcount == 0 && g_session_open) {
        z_drop(z_move(g_session));
        g_session_open = 0;
    }
    pthread_mutex_unlock(&g_session_lock);
    free(s);
}
