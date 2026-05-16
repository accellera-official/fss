/*
 * fss/layout.h — the layout descriptor.
 *
 * A layout describes the byte-by-byte shape of a carrier's data region.
 * Each field is identified by an interned qname plus version and
 * encoding tags, and lives at a fixed (byte_offset, byte_size) within
 * the data.
 *
 * The layout is content-addressable: its 64-bit id is the FNV-1a-64
 * hash of its canonical CBOR encoding.  Two endpoints that build
 * logically identical layouts produce identical CBOR bytes (per
 * RFC 8949 §4.2 deterministic encoding) and therefore identical ids
 * — no coordination required.
 *
 * The layout struct holds BOTH the in-memory field array (for fast
 * access by slot at the receiver) AND the cached CBOR bytes (which
 * travel in the carrier's meta region).
 *
 * See design/10-carrier-redesign.md.
 */

#ifndef FSS_LAYOUT_H
#define FSS_LAYOUT_H

#include "fss/intern.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fss_layout_field {
    fss_qname_t  qname;        /* interned pointer */
    const char  *version;      /* borrowed (string literal or static) */
    const char  *encoding;     /* borrowed */
    uint32_t     byte_offset;
    uint32_t     byte_size;
    bool         mutable_;     /* true => receiver may write this field */
    /* attrs reserved for future encodings (fss:local-ptr length_at, etc).
     * Stored separately in the layout's attrs storage; accessor TBD. */
} fss_layout_field_t;

typedef struct fss_layout {
    uint64_t                  id;            /* FNV-1a-64 of meta_bytes */
    const fss_layout_field_t *fields;
    uint32_t                  fields_len;
    uint32_t                  data_size;     /* total bytes in data region */

    /* Canonical CBOR encoding of the layout — cached at build time. */
    const uint8_t            *meta_bytes;
    uint64_t                  meta_bytes_len;

    bool                      owned_fields;
    bool                      owned_meta;
} fss_layout_t;

/* ---- builder --------------------------------------------------------- */

typedef struct fss_layout_builder fss_layout_builder_t;

fss_layout_builder_t *fss_layout_builder_create(void);
void                  fss_layout_builder_destroy(fss_layout_builder_t *b);

/* Append a field.  byte_offset is taken from the current cursor; the
 * cursor is then advanced by byte_size.  Returns the slot index, or
 * -1 on allocation failure. */
int fss_layout_builder_add(fss_layout_builder_t *b,
                           fss_qname_t qname,
                           const char *version,
                           const char *encoding,
                           uint32_t    byte_size);

/* Append a mutable field — the receiver may write this. */
int fss_layout_builder_add_mutable(fss_layout_builder_t *b,
                                   fss_qname_t qname,
                                   const char *version,
                                   const char *encoding,
                                   uint32_t    byte_size);

/* Pad the cursor to the next multiple of 'align' (power of 2). */
void fss_layout_builder_pad_to(fss_layout_builder_t *b, uint32_t align);

/* Finalise the layout.  Encodes meta_bytes (canonical CBOR), computes
 * id from its hash, transfers ownership of fields and meta_bytes to
 * the layout, and destroys the builder.  Returns NULL on allocation
 * or encoding failure. */
fss_layout_t *fss_layout_builder_build(fss_layout_builder_t *b);

void fss_layout_destroy(fss_layout_t *l);

/* ---- lookup --------------------------------------------------------- */

/* Returns the slot index for an interned qname, or -1 if not present.
 * Linear scan with pointer compare — O(N) but fast (no strcmp). */
int fss_layout_slot_of(const fss_layout_t *l, fss_qname_t qname);

/* ---- CBOR codec ---------------------------------------------------- */

/* Encode a layout (in-memory) as canonical CBOR.  Returns 0 on success,
 * -1 on encoding error or buffer too small.  *out_len holds bytes
 * needed (whether or not it fit in the buffer). */
int fss_layout_encode_cbor(const fss_layout_t *l,
                           uint8_t            *out,
                           uint64_t            out_cap,
                           uint64_t           *out_len);

/* Decode CBOR bytes into a freshly-built layout.  The returned layout
 * has the bytes copied into its meta cache; caller may free its input
 * after this returns.  Returns NULL on parse error. */
fss_layout_t *fss_layout_decode_cbor(const uint8_t *bytes, uint64_t len);

#ifdef __cplusplus
}
#endif
#endif
