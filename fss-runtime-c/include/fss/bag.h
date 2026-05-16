/*
 * fss/bag.h — the FSS bag mechanism, in-process C runtime.
 *
 * Implements the wire shape from cddl/fss-bag.cddl, simplified for
 * in-process use:
 *   - Field bytes are copied into a per-bag arena on add().  The
 *     caller's pointer doesn't need to outlive the bag.
 *   - String fields inside typed structs (e.g. `const char *name`)
 *     are NOT deep-copied; the caller MUST ensure those strings
 *     outlive the bag.  String literals satisfy this.
 *   - No CBOR encoding/decoding; encoding="raw" is the host C struct
 *     layout, suitable for in-process plugin transport.  Cross-process
 *     transports would add a CBOR layer above this runtime.
 */

#ifndef FSS_BAG_H
#define FSS_BAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- types ------------------------------------------------------------- */

typedef struct fss_bag_field {
    const char *qname;          /* e.g. "fss-community:basics/identity" */
    const char *version;        /* e.g. "0.1.0" */
    const char *encoding;       /* "raw" / "cbor" / "sub-bag" / ... */
    const void *bytes;          /* points into the bag's arena */
    size_t      bytes_len;
} fss_bag_field_t;

typedef struct fss_bag {
    fss_bag_field_t *fields;
    size_t           fields_len;
    size_t           fields_cap;

    uint8_t *arena;
    size_t   arena_used;
    size_t   arena_cap;

    /* If true, the corresponding buffer was allocated with malloc /
     * realloc and must be freed in fss_bag_clear().  If false, the
     * buffer is caller-owned (e.g. stack-allocated via
     * FSS_BAG_STACK_DEFINE) and we never free it; if growth is needed
     * we malloc a fresh buffer and switch to heap mode. */
    bool             fields_heap;
    bool             arena_heap;
} fss_bag_t;

/* Declare a stack-resident fss_bag_t with caller-owned inline storage.
 *
 * Use this for hot-path bags (TLM transactions etc.) where the
 * malloc/free in fss_bag_clear() would dominate cost.  No `clear`
 * call is needed at end of scope — the buffers are on the stack —
 * but if the inline capacity is exceeded we transparently fall back
 * to heap allocation, in which case the user MUST eventually call
 * fss_bag_clear().
 *
 *   FSS_BAG_STACK_DEFINE(req, 8, 256);   // 8 field slots, 256-byte arena
 *
 * Use fss_bag_reset() to recycle between iterations. */
#define FSS_BAG_STACK_DEFINE(name, n_fields_, n_bytes_)            \
    fss_bag_field_t name##_fields_[(n_fields_)];                   \
    uint8_t         name##_arena_[(n_bytes_)];                     \
    fss_bag_t name = {                                             \
        .fields    = name##_fields_, .fields_cap = (n_fields_),    \
        .arena     = name##_arena_,  .arena_cap  = (n_bytes_),     \
    }

/* ---- lifecycle --------------------------------------------------------- */

/* A zero-initialised bag (e.g. `fss_bag_t b = {0};`) is valid and
 * empty.  No init() call is required.  fss_bag_clear() returns it to
 * the empty state and frees any heap-allocated buffers.  Caller-owned
 * buffers (FSS_BAG_STACK_DEFINE) are NOT freed. */
void fss_bag_clear(fss_bag_t *b);

/* Recycle a bag for reuse without freeing its buffers.  Cheap (O(1)).
 * After fss_bag_reset(b), b is empty but retains whatever capacity
 * has been allocated.  Use this for hot-path bags. */
void fss_bag_reset(fss_bag_t *b);

/* ---- field add / introspection ----------------------------------------- */

/* Add a field, copying `bytes` into the bag's arena.  `qname`,
 * `version`, and `encoding` are stored as borrowed pointers — they
 * MUST outlive the bag (string literals are fine).  Returns 0 on
 * success, -1 on allocation failure. */
int fss_bag_add(fss_bag_t  *b,
                const char *qname,
                const char *version,
                const char *encoding,
                const void *bytes,
                size_t      bytes_len);

/* Add a field, copying `qname`, `version`, `encoding`, AND `bytes`
 * into the bag's arena.  The caller's strings can be transient —
 * the bag owns the copies.  Returns 0 on success, -1 on failure. */
int fss_bag_add_copy(fss_bag_t  *b,
                     const char *qname,
                     const char *version,
                     const char *encoding,
                     const void *bytes,
                     size_t      bytes_len);

/* Look up the most-recently-added field by qname.  Returns NULL if
 * not found.  Pointer is valid until the next mutation of `b`. */
const fss_bag_field_t *fss_bag_lookup(const fss_bag_t *b, const char *qname);

/* Iteration. */
size_t                 fss_bag_count(const fss_bag_t *b);
const fss_bag_field_t *fss_bag_field(const fss_bag_t *b, size_t i);

/* Update the bytes payload of an existing field in-place.
 *
 * The new bytes are written directly into the bag's arena at the same
 * offset as the original bytes.  This is only safe when:
 *   (a) the field was added with fss_bag_add_copy() or fss_bag_add(),
 *   (b) new_len <= original bytes_len (no arena growth needed), and
 *   (c) the bag has not been reset or cleared since the field was added.
 *
 * Intended for the pre-filled pool pattern: build the bag once at
 * startup with all qname/version/encoding strings in place, then on
 * each hot-path call only overwrite the one or two fields that change
 * (e.g. address, payload) without touching the string metadata.
 *
 * Returns 0 on success, -1 if index is out of range or new_len exceeds
 * the original allocation. */
static inline int
fss_bag_update_bytes(fss_bag_t  *b,
                     size_t      field_index,
                     const void *new_bytes,
                     size_t      new_len)
{
    if (field_index >= b->fields_len)
        return -1;
    fss_bag_field_t *f = &b->fields[field_index];
    if (new_len > f->bytes_len)
        return -1;
    if (new_bytes && new_len)
        __builtin_memcpy((void *)f->bytes, new_bytes, new_len);
    f->bytes_len = new_len;
    return 0;
}

#ifdef __cplusplus
}
#endif
#endif
