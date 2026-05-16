/*
 * zenoh_helpers.c — implementation of the FSS-over-Zenoh helpers.
 *
 * Targets eclipse-zenoh-c v1.x.  The API is in flux pre-2.0 — if
 * compilation fails on a different zenoh-c, the failures point at
 * the few z_* functions used below.
 */

#include "zenoh_helpers.h"
#include <fss/bag.h>
#include <fss/carrier.h>
#include <fss/cbor.h>
#include <fss/layout.h>

#include <zenoh.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ----------------------------------------------------------------------- */

#define BAG_BUF_SIZE 65536

/* Extract bytes from a z_loaned_bytes_t into a freshly-allocated
 * heap buffer.  Caller frees.  Returns NULL on empty / error. */
static uint8_t *
loaned_bytes_dup(const z_loaned_bytes_t *lb, size_t *out_len)
{
    if (!lb) { *out_len = 0; return NULL; }
    z_owned_slice_t slice;
    if (z_bytes_to_slice(lb, &slice) != Z_OK) { *out_len = 0; return NULL; }

    const z_loaned_slice_t *ls = z_slice_loan(&slice);
    size_t len = z_slice_len(ls);
    const uint8_t *data = z_slice_data(ls);

    uint8_t *buf = malloc(len ? len : 1);
    if (buf && len) memcpy(buf, data, len);
    *out_len = len;

    z_drop(z_move(slice));
    return buf;
}

struct queryable_entry {
    z_owned_queryable_t      q;

    /* Either static (pre-encoded payload) or handler-driven */
    uint8_t                 *static_payload;
    size_t                   static_payload_len;

    fss_pp_handler_t         handler;
    void                    *handler_ctx;

    /* Carrier handler variant — set when handler == NULL and
     * carrier_handler != NULL. */
    fss_pp_carrier_handler_t carrier_handler;
    size_t                   carrier_resp_cap;

    char                    *keyexpr_owned;

    struct queryable_entry  *next;
};

struct fss_pp_session {
    z_owned_session_t       z;
    char                   *node_name;
    struct queryable_entry *queryables;   /* linked list, freed on close */
};

/* ----------------------------------------------------------------------- */

static void
free_queryable(struct queryable_entry *e)
{
    z_drop(z_move(e->q));
    free(e->static_payload);
    free(e->keyexpr_owned);
    free(e);
}

/* ----------------------------------------------------------------------- */
/* Session lifecycle                                                       */
/* ----------------------------------------------------------------------- */

fss_pp_session_t *
fss_pp_open(const char *node_name, const char *mode, const char *endpoint)
{
    fss_pp_session_t *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->node_name = strdup(node_name);

    z_owned_config_t cfg;
    z_config_default(&cfg);

    if (mode && endpoint) {
        char value[256];
        if (strcmp(mode, "listen") == 0) {
            /* Router mode: listens, routes between connected clients/peers. */
            zc_config_insert_json5(z_loan_mut(cfg), "mode", "\"router\"");
            snprintf(value, sizeof value, "[\"%s\"]", endpoint);
            zc_config_insert_json5(z_loan_mut(cfg),
                                   "listen/endpoints", value);
        } else if (strcmp(mode, "connect") == 0) {
            /* Client mode: connects to a router. */
            zc_config_insert_json5(z_loan_mut(cfg), "mode", "\"client\"");
            snprintf(value, sizeof value, "[\"%s\"]", endpoint);
            zc_config_insert_json5(z_loan_mut(cfg),
                                   "connect/endpoints", value);
        }
    }

    if (z_open(&s->z, z_move(cfg), NULL) != Z_OK) {
        free(s->node_name);
        free(s);
        return NULL;
    }
    return s;
}

void
fss_pp_close(fss_pp_session_t *s)
{
    if (!s) return;
    while (s->queryables) {
        struct queryable_entry *e = s->queryables;
        s->queryables = e->next;
        free_queryable(e);
    }
    z_close(z_move(s->z), NULL);
    free(s->node_name);
    free(s);
}

const char *
fss_pp_node_name(const fss_pp_session_t *s) { return s->node_name; }

/* ----------------------------------------------------------------------- */
/* Serve queryables                                                        */
/* ----------------------------------------------------------------------- */

/* Common queryable callback that handles either the static-payload
 * case OR the handler case.  Discriminated by `handler == NULL`. */
static void
on_query(z_loaned_query_t *q, void *ctx)
{
    struct queryable_entry *e = ctx;

    z_view_keyexpr_t reply_keyexpr;
    z_view_keyexpr_from_str(&reply_keyexpr, e->keyexpr_owned);

    if (e->handler == NULL && e->carrier_handler == NULL) {
        /* static payload */
        z_owned_bytes_t payload;
        z_bytes_copy_from_buf(&payload,
                              e->static_payload, e->static_payload_len);
        z_query_reply(q, z_loan(reply_keyexpr), z_move(payload), NULL);
        return;
    }

    /* Extract raw query payload bytes. */
    const z_loaned_bytes_t *qp = z_query_payload(q);
    size_t   qp_len = 0;
    uint8_t *qp_buf = qp ? loaned_bytes_dup(qp, &qp_len) : NULL;

    if (e->carrier_handler) {
        /* Carrier path: pass wire bytes directly to handler. */
        uint8_t *resp_buf = malloc(e->carrier_resp_cap);
        size_t   resp_len = 0;
        int rc = -1;
        if (resp_buf && qp_buf) {
            rc = e->carrier_handler(e->handler_ctx,
                                    qp_buf, qp_len,
                                    resp_buf, e->carrier_resp_cap,
                                    &resp_len);
        }
        if (rc == 0 && resp_len > 0) {
            z_owned_bytes_t payload;
            z_bytes_copy_from_buf(&payload, resp_buf, resp_len);
            z_query_reply(q, z_loan(reply_keyexpr), z_move(payload), NULL);
        }
        free(resp_buf);
        free(qp_buf);
        return;
    }

    /* Bag handler path. */
    fss_bag_t req = {0};
    if (qp_buf) {
        fss_bag_decode_cbor(qp_buf, qp_len, &req);
        free(qp_buf);
    }

    fss_bag_t resp = {0};
    e->handler(e->handler_ctx, &req, &resp);

    uint8_t  buf[BAG_BUF_SIZE];
    size_t   buf_len;
    if (fss_bag_encode_cbor(&resp, buf, sizeof buf, &buf_len) == 0) {
        z_owned_bytes_t payload;
        z_bytes_copy_from_buf(&payload, buf, buf_len);
        z_query_reply(q, z_loan(reply_keyexpr), z_move(payload), NULL);
    }

    fss_bag_clear(&req);
    fss_bag_clear(&resp);
}

static int
declare_common(fss_pp_session_t *s, const char *keyexpr,
               struct queryable_entry *e)
{
    z_view_keyexpr_t k;
    if (z_view_keyexpr_from_str(&k, keyexpr) != Z_OK) return -1;

    z_owned_closure_query_t cb;
    z_closure(&cb, on_query, NULL, e);

    if (z_declare_queryable(z_loan(s->z), &e->q,
                            z_loan(k), z_move(cb), NULL) != Z_OK) {
        return -1;
    }

    /* Push onto the session's owned list. */
    e->next = s->queryables;
    s->queryables = e;
    return 0;
}

int
fss_pp_serve_static(fss_pp_session_t *s,
                    const char       *keyexpr,
                    const fss_bag_t  *bag)
{
    struct queryable_entry *e = calloc(1, sizeof *e);
    if (!e) return -1;
    e->keyexpr_owned = strdup(keyexpr);
    e->static_payload = malloc(BAG_BUF_SIZE);
    if (!e->static_payload) { free(e->keyexpr_owned); free(e); return -1; }
    if (fss_bag_encode_cbor(bag, e->static_payload, BAG_BUF_SIZE,
                            &e->static_payload_len) != 0) {
        free(e->static_payload); free(e->keyexpr_owned); free(e);
        return -1;
    }
    if (declare_common(s, keyexpr, e) != 0) {
        free(e->static_payload); free(e->keyexpr_owned); free(e);
        return -1;
    }
    return 0;
}

int
fss_pp_serve(fss_pp_session_t *s,
             const char       *keyexpr,
             fss_pp_handler_t  handler,
             void             *ctx)
{
    struct queryable_entry *e = calloc(1, sizeof *e);
    if (!e) return -1;
    e->keyexpr_owned = strdup(keyexpr);
    e->handler       = handler;
    e->handler_ctx   = ctx;
    if (declare_common(s, keyexpr, e) != 0) {
        free(e->keyexpr_owned); free(e);
        return -1;
    }
    return 0;
}

int
fss_pp_serve_carrier(fss_pp_session_t         *s,
                     const char               *keyexpr,
                     fss_pp_carrier_handler_t  handler,
                     void                     *ctx,
                     size_t                    resp_cap)
{
    struct queryable_entry *e = calloc(1, sizeof *e);
    if (!e) return -1;
    e->keyexpr_owned    = strdup(keyexpr);
    e->carrier_handler  = handler;
    e->handler_ctx      = ctx;
    e->carrier_resp_cap = resp_cap;
    if (declare_common(s, keyexpr, e) != 0) {
        free(e->keyexpr_owned); free(e);
        return -1;
    }
    return 0;
}

/* ----------------------------------------------------------------------- */
/* Query                                                                    */
/* ----------------------------------------------------------------------- */

struct reply_state {
    pthread_mutex_t m;
    pthread_cond_t  c;
    int             done;
    int             err;
    uint8_t        *bytes;
    size_t          len;
};

static void
on_reply(z_loaned_reply_t *reply, void *ctx)
{
    struct reply_state *s = ctx;
    pthread_mutex_lock(&s->m);
    if (s->done) { pthread_mutex_unlock(&s->m); return; }

    if (z_reply_is_ok(reply)) {
        const z_loaned_sample_t *sample = z_reply_ok(reply);
        const z_loaned_bytes_t  *payload = z_sample_payload(sample);
        if (payload) {
            size_t len;
            s->bytes = loaned_bytes_dup(payload, &len);
            s->len   = len;
            s->err   = 0;
        } else {
            s->err = -1;
        }
    } else {
        s->err = -1;
    }
    s->done = 1;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
}

static void
on_reply_drop(void *ctx)
{
    struct reply_state *s = ctx;
    pthread_mutex_lock(&s->m);
    /* If we never got a reply, signal done so the waiter wakes up. */
    if (!s->done) {
        s->done = 1;
        s->err  = -2;
        pthread_cond_signal(&s->c);
    }
    pthread_mutex_unlock(&s->m);
}

int
fss_pp_query(fss_pp_session_t *s,
             const char       *keyexpr,
             const fss_bag_t  *request,
             fss_bag_t        *response,
             uint32_t          timeout_ms)
{
    uint8_t req_buf[BAG_BUF_SIZE];
    size_t  req_len;
    if (fss_bag_encode_cbor(request, req_buf, sizeof req_buf, &req_len) != 0)
        return -3;

    struct reply_state st = {0};
    pthread_mutex_init(&st.m, NULL);
    pthread_cond_init(&st.c, NULL);

    z_view_keyexpr_t k;
    if (z_view_keyexpr_from_str(&k, keyexpr) != Z_OK) {
        pthread_mutex_destroy(&st.m);
        pthread_cond_destroy(&st.c);
        return -1;
    }

    z_owned_closure_reply_t cb;
    z_closure(&cb, on_reply, on_reply_drop, &st);

    z_get_options_t opts;
    z_get_options_default(&opts);
    z_owned_bytes_t payload;
    z_bytes_copy_from_buf(&payload, req_buf, req_len);
    opts.payload    = z_move(payload);
    opts.timeout_ms = timeout_ms;

    if (z_get(z_loan(s->z), z_loan(k), "", z_move(cb), &opts) != Z_OK) {
        pthread_mutex_destroy(&st.m);
        pthread_cond_destroy(&st.c);
        return -1;
    }

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

    pthread_mutex_lock(&st.m);
    while (!st.done) {
        if (pthread_cond_timedwait(&st.c, &st.m, &ts) != 0) {
            st.err = -2;
            break;
        }
    }
    pthread_mutex_unlock(&st.m);

    int rc = st.err;
    if (rc == 0 && st.bytes) {
        if (fss_bag_decode_cbor(st.bytes, st.len, response) != 0) rc = -3;
    }
    free(st.bytes);
    pthread_mutex_destroy(&st.m);
    pthread_cond_destroy(&st.c);
    return rc;
}

int
fss_pp_query_carrier(fss_pp_session_t    *s,
                     const char          *keyexpr,
                     const fss_carrier_t *request,
                     const fss_layout_t  *layout,
                     fss_carrier_t       *response,
                     uint32_t             timeout_ms)
{
    /* Serialise request carrier to wire form. */
    uint64_t wire_cap = fss_carrier_wire_size(request, layout);
    uint8_t *wire     = malloc(wire_cap);
    if (!wire) return -1;

    uint64_t wire_len = 0;
    if (fss_carrier_to_wire(request, layout, wire, wire_cap, &wire_len) != 0) {
        free(wire);
        return -3;
    }

    struct reply_state st = {0};
    pthread_mutex_init(&st.m, NULL);
    pthread_cond_init(&st.c, NULL);

    z_view_keyexpr_t k;
    if (z_view_keyexpr_from_str(&k, keyexpr) != Z_OK) {
        free(wire);
        pthread_mutex_destroy(&st.m);
        pthread_cond_destroy(&st.c);
        return -1;
    }

    z_owned_closure_reply_t cb;
    z_closure(&cb, on_reply, on_reply_drop, &st);

    z_get_options_t opts;
    z_get_options_default(&opts);
    z_owned_bytes_t payload;
    z_bytes_copy_from_buf(&payload, wire, (size_t)wire_len);
    opts.payload    = z_move(payload);
    opts.timeout_ms = timeout_ms;
    free(wire);

    if (z_get(z_loan(s->z), z_loan(k), "", z_move(cb), &opts) != Z_OK) {
        pthread_mutex_destroy(&st.m);
        pthread_cond_destroy(&st.c);
        return -1;
    }

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

    pthread_mutex_lock(&st.m);
    while (!st.done) {
        if (pthread_cond_timedwait(&st.c, &st.m, &ts) != 0) {
            st.err = -2;
            break;
        }
    }
    pthread_mutex_unlock(&st.m);

    int rc = st.err;
    if (rc == 0 && st.bytes) {
        /* Deserialise response wire bytes back into the carrier. */
        fss_layout_t *resp_layout = fss_layout_decode_cbor(
            st.bytes + 24,   /* meta_offset from wire header */
            0);              /* will be read from header */

        /* The wire header at bytes[24..31] is meta_offset, [32..39] meta_size. */
        uint64_t meta_off, meta_size;
        if (st.len >= 40) {
            memcpy(&meta_off,  st.bytes + 24, 8);
            memcpy(&meta_size, st.bytes + 32, 8);
            if (meta_off + meta_size <= st.len) {
                resp_layout = fss_layout_decode_cbor(
                    st.bytes + meta_off, meta_size);
            } else {
                resp_layout = NULL;
            }
        } else {
            resp_layout = NULL;
        }

        if (!resp_layout) {
            rc = -3;
        } else {
            if (fss_carrier_from_wire(st.bytes, st.len, resp_layout, response) != 0)
                rc = -3;
            fss_layout_destroy(resp_layout);
        }
    }
    free(st.bytes);
    pthread_mutex_destroy(&st.m);
    pthread_cond_destroy(&st.c);
    return rc;
}
