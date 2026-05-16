/*
 * fss/carrier.h — the standard wire shape, point-to-point.
 *
 * A carrier is a layout-described byte payload.  It is the only thing
 * FSS sends.  It carries:
 *
 *   layout_id  — first 64-bit word, content hash of the layout.  A
 *                receiver can dispatch on this without decoding anything
 *                else: "if (layout_id == TLM_GP) { native dispatch; }".
 *   layout     — pointer to the layout descriptor.  Always present.
 *                Slow-path receivers walk this to make sense of payload.
 *   payload    — the bytes themselves.  Slot k lives at offset
 *                layout->fields[k].byte_offset for byte_size bytes.
 *
 * A receiver that statically knows the layout (e.g. compiled-in
 * constants) treats the payload as a struct: O(1) field access.  A
 * receiver that doesn't recognise the layout_id can still read every
 * field via the layout's offsets — slower but always works.
 */

#ifndef FSS_CARRIER_H
#define FSS_CARRIER_H

#include "fss/layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fss_carrier {
    /* layout_id MUST be at offset 0 — receivers may dispatch on it
     * without dereferencing anything else. */
    uint64_t            layout_id;
    const fss_layout_t *layout;
    uint8_t            *payload;
    uint32_t            payload_len;
    bool                payload_heap;   /* true => free in fss_carrier_free */
} fss_carrier_t;

/* Initialise with caller-owned payload.  No allocation. */
static inline void
fss_carrier_init(fss_carrier_t      *c,
                 const fss_layout_t *layout,
                 uint8_t            *payload,
                 uint32_t            payload_len)
{
    c->layout_id    = layout->id;
    c->layout       = layout;
    c->payload      = payload;
    c->payload_len  = payload_len;
    c->payload_heap = false;
}

/* Allocate a heap-backed payload sized to layout->payload_size. */
int  fss_carrier_alloc(fss_carrier_t *c, const fss_layout_t *layout);
void fss_carrier_free (fss_carrier_t *c);

/* Field access by slot — O(1).  Caller is expected to know the slot
 * index from layout build time, or look it up once via
 * fss_layout_slot_of(). */
static inline void *
fss_carrier_at(const fss_carrier_t *c, int slot)
{
    return c->payload + c->layout->fields[slot].byte_offset;
}

#ifdef __cplusplus
}
#endif
#endif
