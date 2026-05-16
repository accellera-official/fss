/*
 * zenoh_helpers.h — minimal FSS-over-Zenoh runtime for the
 * tlm-pingpong example.
 *
 * Three primitives are enough:
 *   1. open / close a session
 *   2. register a carrier queryable
 *   3. issue a synchronous carrier query
 */

#ifndef FSS_PP_ZENOH_HELPERS_H
#define FSS_PP_ZENOH_HELPERS_H

#include <fss/carrier.h>
#include <fss/layout.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fss_pp_session fss_pp_session_t;

/* ---- session ----------------------------------------------------------- */

fss_pp_session_t *fss_pp_open(const char *node_name,
                              const char *mode,
                              const char *endpoint);
void               fss_pp_close(fss_pp_session_t *s);
const char        *fss_pp_node_name(const fss_pp_session_t *s);

/* ---- carrier variants -------------------------------------------------- */

/* Carrier handler: receives wire bytes, writes response wire bytes. */
typedef int (*fss_pp_carrier_handler_t)(void          *ctx,
                                        const uint8_t *req_wire,
                                        size_t         req_len,
                                        uint8_t       *resp_wire,
                                        size_t         resp_cap,
                                        size_t        *resp_len);

/* Register a queryable at `keyexpr` driven by a carrier handler. */
int fss_pp_serve_carrier(fss_pp_session_t         *s,
                         const char               *keyexpr,
                         fss_pp_carrier_handler_t  handler,
                         void                     *ctx,
                         size_t                    resp_cap);

/* Issue a synchronous carrier query. */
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
