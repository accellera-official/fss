/*
 * zenoh_helpers.h — minimal FSS-over-Zenoh runtime for the
 * tlm-pingpong example.
 *
 * Three primitives are enough:
 *   1. open / close a session
 *   2. register a "static" queryable that returns a fixed bag
 *      (used for manifest and bootstrap distribution)
 *   3. register a "handler" queryable + issue a synchronous query
 *      (used for control / lifecycle / TLM RPC)
 *
 * Carrier variants (fss_pp_serve_carrier / fss_pp_query_carrier) work
 * with raw wire bytes and bypass bag/CBOR entirely on the hot path.
 */

#ifndef FSS_PP_ZENOH_HELPERS_H
#define FSS_PP_ZENOH_HELPERS_H

#include <fss/bag.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fss_pp_session fss_pp_session_t;

/* ---- session ----------------------------------------------------------- */

/* `mode` controls how the peer joins the federation:
 *   "listen"  — open a TCP listener at endpoint (used by the orchestrator)
 *   "connect" — connect to a TCP endpoint (used by spawned children)
 *   NULL      — default zenoh peer mode (multicast discovery; may not work)
 *
 * `endpoint` is a zenoh endpoint string like "tcp/127.0.0.1:17447"; ignored
 * if `mode` is NULL.
 */
fss_pp_session_t *fss_pp_open(const char *node_name,
                              const char *mode,
                              const char *endpoint);
void               fss_pp_close(fss_pp_session_t *s);
const char        *fss_pp_node_name(const fss_pp_session_t *s);

/* ---- serve (queryables) ----------------------------------------------- */

/* Register a queryable at `keyexpr` that always returns a copy of
 * `bag`.  The session takes a CBOR snapshot of the bag at registration
 * time; subsequent mutations to `bag` are NOT reflected.  Used for
 * manifest / bootstrap. */
int fss_pp_serve_static(fss_pp_session_t *s,
                        const char       *keyexpr,
                        const fss_bag_t  *bag);

/* Handler signature: receives the decoded request, fills the response. */
typedef int (*fss_pp_handler_t)(void              *ctx,
                                const fss_bag_t   *request,
                                fss_bag_t         *response);

/* Register a queryable at `keyexpr` driven by `handler`. */
int fss_pp_serve(fss_pp_session_t *s,
                 const char       *keyexpr,
                 fss_pp_handler_t  handler,
                 void             *ctx);

/* ---- query ------------------------------------------------------------- */

/* Issue a synchronous query.  Returns 0 on success, -1 on transport
 * error, -2 on timeout, -3 on decode error. */
int fss_pp_query(fss_pp_session_t *s,
                 const char       *keyexpr,
                 const fss_bag_t  *request,
                 fss_bag_t        *response,
                 uint32_t          timeout_ms);

/* ---- carrier variants -------------------------------------------------- */

/* Carrier handler: receives wire bytes, writes response wire bytes.
 * `req_wire`/`req_len` are the incoming carrier bytes.
 * The handler must write the response into `resp_wire` (capacity
 * `resp_cap`) and set `*resp_len`.  Returns 0 on success, -1 on error. */
typedef int (*fss_pp_carrier_handler_t)(void          *ctx,
                                        const uint8_t *req_wire,
                                        size_t         req_len,
                                        uint8_t       *resp_wire,
                                        size_t         resp_cap,
                                        size_t        *resp_len);

/* Register a queryable at `keyexpr` driven by a carrier handler.
 * `resp_cap` is the maximum response wire size the handler will produce;
 * the helper pre-allocates a buffer of that size per query. */
int fss_pp_serve_carrier(fss_pp_session_t         *s,
                         const char               *keyexpr,
                         fss_pp_carrier_handler_t  handler,
                         void                     *ctx,
                         size_t                    resp_cap);

/* Issue a synchronous carrier query.
 * Serialises `request` to wire form, sends it, deserialises the response
 * into `response` (which must already be allocated via fss_carrier_alloc).
 * `layout` is the shared layout known to both sides.
 * Returns 0 on success, -1 transport error, -2 timeout, -3 decode error. */
int fss_pp_query_carrier(fss_pp_session_t    *s,
                         const char          *keyexpr,
                         const fss_carrier_t *request,
                         const fss_layout_t  *layout,
                         fss_carrier_t       *response,
                         uint32_t             timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
