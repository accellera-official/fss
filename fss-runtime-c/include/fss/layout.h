/*
 * fss/layout.h — the layout descriptor.
 *
 * A layout describes the byte-by-byte shape of a carrier's payload.
 * Each field is identified by an interned qname plus version and
 * encoding tags, and lives at a fixed (byte_offset, byte_size) within
 * the payload.
 *
 * The layout is content-addressable: its 64-bit id is a hash of the
 * (qname, version, encoding, byte_offset, byte_size) tuples in order.
 * Two endpoints that build the same layout get the same id without any
 * coordination — that is how a receiver knows what shape the bytes are.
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
} fss_layout_field_t;

typedef struct fss_layout {
    uint64_t                  id;            /* content hash, cached */
    const fss_layout_field_t *fields;
    uint32_t                  fields_len;
    uint32_t                  payload_size;  /* byte_offset+byte_size of last field */
    bool                      owned_fields;  /* if true, fields was malloc'd */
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

/* Pad the cursor to the next multiple of 'align' (power of 2). */
void fss_layout_builder_pad_to(fss_layout_builder_t *b, uint32_t align);

/* Finalise the layout.  Computes id, transfers field ownership, and
 * destroys the builder.  Returns NULL on allocation failure. */
fss_layout_t *fss_layout_builder_build(fss_layout_builder_t *b);

void fss_layout_destroy(fss_layout_t *l);

/* ---- lookup --------------------------------------------------------- */

/* Returns the slot index for an interned qname, or -1 if not present.
 * Linear scan with pointer compare — O(N) but fast (no strcmp). */
int fss_layout_slot_of(const fss_layout_t *l, fss_qname_t qname);

#ifdef __cplusplus
}
#endif
#endif
