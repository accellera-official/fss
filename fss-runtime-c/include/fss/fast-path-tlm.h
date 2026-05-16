/*
 * fss/fast-path-tlm.h — capability-negotiated direct fast path
 *                       for TLM-shaped transactions.
 *
 * The bag mechanism is the universal slow path: every transport
 * speaks it.  When two peers are co-located in the same process AND
 * both speak this contract, they may negotiate a direct fnptr at
 * connect time and bypass the bag layer entirely on the hot path.
 *
 * Negotiation flow (from the consumer's side, e.g. fss_sc_wrapper):
 *
 *   1. After load / connect, send a query bag at the peer's stream
 *      whose first field has qname FSS_FASTPATH_TLM_PROBE_QNAME and
 *      empty bytes.
 *
 *   2. The peer either:
 *      a) supports it: reply contains a single field of qname
 *         FSS_FASTPATH_TLM_HANDLE_QNAME carrying a `handle` (handler
 *         fnptr + ctx).  Consumer casts and stores them.
 *      b) doesn't: reply is empty or carries a status.  Consumer
 *         continues to use the bag-based path.
 *
 *   3. On the hot path, consumer calls `handler(ctx, &txn)` directly.
 *
 * Contract: `fss_fastpath_tlm_txn_t` is a flat POD struct.  The
 * provider's handler reads/writes it in place.  No bag, no
 * allocation, no string lookup.
 */

#ifndef FSS_FAST_PATH_TLM_H
#define FSS_FAST_PATH_TLM_H

#include "fss/bag.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FSS_FASTPATH_TLM_PROBE_QNAME    "fss-community:fast-path/probe-in-proc-tlm"
#define FSS_FASTPATH_TLM_HANDLE_QNAME   "fss-community:fast-path/in-proc-tlm-handle"
#define FSS_FASTPATH_TLM_VERSION        "0.1.0"

/* Direction is encoded as int for ABI portability (avoid enum tag
 * mismatches between TUs). */
#define FSS_FASTPATH_TLM_READ   0
#define FSS_FASTPATH_TLM_WRITE  1

/* The hot-path transaction object.  Flat, POD. */
typedef struct fss_fastpath_tlm_txn {
    uint64_t  address;
    uint64_t  size;
    int       direction;        /* 0 = read, 1 = write */
    uint8_t  *data;             /* in for write, out for read */
    int       status;           /* 0 = ok, non-zero = error */
} fss_fastpath_tlm_txn_t;

/* Provider's handler.  `ctx` is whatever opaque pointer the provider
 * registered alongside the handler. */
typedef void (*fss_fastpath_tlm_handler_t)(
    void                    *ctx,
    fss_fastpath_tlm_txn_t  *txn);

/* Wire shape for advertising / receiving the (handler, ctx) pair.
 * Pointers are cast to uintptr_t to make the struct POD-stable. */
typedef struct fss_fastpath_tlm_handle {
    uintptr_t handler;
    uintptr_t ctx;
} fss_fastpath_tlm_handle_t;

int  fss_bag_set_fastpath_tlm_handle(fss_bag_t *b,
                                     const fss_fastpath_tlm_handle_t *v);
bool fss_bag_get_fastpath_tlm_handle(const fss_bag_t *b,
                                     fss_fastpath_tlm_handle_t *out);

#ifdef __cplusplus
}
#endif
#endif
