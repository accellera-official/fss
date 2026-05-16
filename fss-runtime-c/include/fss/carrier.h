/*
 * fss/carrier.h — the FSS carrier mechanism (the unit of FSS communication).
 *
 * A carrier is a 5-word header pointing at two byte regions: the data
 * (transmitted content) and the meta (CBOR-encoded layout description).
 *
 *   id        : u64 at offset 0 — content hash of the canonical CBOR meta.
 *               A receiver dispatches on this with one load instruction;
 *               no parsing required.
 *   data_ptr  : pointer to the data bytes (in-memory) or u64 offset
 *               from carrier start (on wire).
 *   data_size : u64 — size of the data region in bytes.
 *   meta_ptr  : pointer to the CBOR-encoded layout descriptor
 *               (in-memory) or u64 offset (on wire).
 *   meta_size : u64 — size of the CBOR meta in bytes.
 *
 * The byte layout is identical in-memory and on-wire; only the
 * interpretation of meta_ptr and data_ptr shifts (pointers vs offsets).
 *
 * See design/10-carrier-redesign.md for the full specification.
 */

#ifndef FSS_CARRIER_H
#define FSS_CARRIER_H

#include "fss/layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fss_carrier {
    uint64_t  id;          /* offset 0 — FNV-1a-64 of canonical CBOR meta */
    void     *data_ptr;    /* in-memory: pointer; on wire: u64 offset */
    uint64_t  data_size;
    void     *meta_ptr;    /* in-memory: pointer; on wire: u64 offset */
    uint64_t  meta_size;
} fss_carrier_t;

_Static_assert(sizeof(fss_carrier_t) == 40, "fss_carrier_t must be 5 u64 words");

/* Initialise a carrier from a layout, with caller-owned data buffer.
 * The meta_ptr/meta_size point at the layout's cached CBOR bytes.
 * No allocation. */
static inline void
fss_carrier_init(fss_carrier_t      *c,
                 const fss_layout_t *layout,
                 void               *data_ptr,
                 uint64_t            data_size)
{
    c->id        = layout->id;
    c->data_ptr  = data_ptr;
    c->data_size = data_size;
    c->meta_ptr  = (void *)layout->meta_bytes;
    c->meta_size = layout->meta_bytes_len;
}

/* Allocate a heap-backed data buffer sized to layout->data_size,
 * zero-initialised.  meta_ptr points at layout's cached CBOR bytes. */
int  fss_carrier_alloc(fss_carrier_t *c, const fss_layout_t *layout);

/* Free the data buffer (only if allocated by fss_carrier_alloc).
 * The meta is owned by the layout and is never freed by the carrier. */
void fss_carrier_free (fss_carrier_t *c);

#ifdef __cplusplus
}
#endif
#endif
