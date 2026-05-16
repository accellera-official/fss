/*
 * carrier.c — heap-backing helpers and bridge serialisation.
 */

#include "fss/carrier.h"

#include <stdlib.h>
#include <string.h>

int
fss_carrier_alloc(fss_carrier_t *c, const fss_layout_t *layout)
{
    void *data = calloc(1, layout->data_size);
    if (!data) return -1;
    c->id        = layout->id;
    c->data_ptr  = data;
    c->data_size = layout->data_size;
    c->meta_ptr  = (void *)layout->meta_bytes;
    c->meta_size = layout->meta_bytes_len;
    return 0;
}

void
fss_carrier_free(fss_carrier_t *c)
{
    free(c->data_ptr);
    c->data_ptr  = NULL;
    c->data_size = 0;
    c->meta_ptr  = NULL;
    c->meta_size = 0;
}

/* ---- Bridge translation ------------------------------------------- */
/*
 * Wire layout (v0.1, simple scheme):
 *
 *   [0:39]   header (5 u64 LE):
 *      0:7   id
 *      8:15  data_offset (40)              -- always after header
 *     16:23  data_size_total               -- includes inlined fss:local-ptr regions
 *     24:31  meta_offset (40 + data_size_total)
 *     32:39  meta_size
 *   [40 .. 40+data_size]               original data region (verbatim)
 *   [40+data_size .. 40+data_size_total]  inlined regions for fss:local-ptr fields,
 *                                          in field-index order
 *   [40+data_size_total .. ...]        meta bytes (CBOR)
 *
 * For each fss:local-ptr field in the layout, the pointer's 8 bytes
 * in the data region are overwritten with the OFFSET (within the
 * wire blob) of the inlined bytes.  On the receiver side, the
 * bridge re-allocates buffers for each inlined region and patches
 * the data region's pointer fields with the new addresses.
 *
 * NOTE: this means the wire blob's data region is NOT bit-identical
 * to the in-proc data region (pointers are patched).  Receivers MUST
 * use fss_carrier_from_wire to reconstruct.
 */

static uint64_t
sum_local_ptr_lengths(const fss_carrier_t *c, const fss_layout_t *layout)
{
    uint64_t total = 0;
    const uint8_t *data = (const uint8_t *)c->data_ptr;
    for (uint32_t i = 0; i < layout->fields_len; i++) {
        const fss_layout_field_t *f = &layout->fields[i];
        if (strcmp(f->encoding, FSS_ENC_LOCAL_PTR) == 0) {
            uint32_t len;
            memcpy(&len, data + f->length_at, sizeof len);
            total += len;
        }
    }
    return total;
}

uint64_t
fss_carrier_wire_size(const fss_carrier_t *c, const fss_layout_t *layout)
{
    return 40 + c->data_size + sum_local_ptr_lengths(c, layout) + c->meta_size;
}

int
fss_carrier_to_wire(const fss_carrier_t *c,
                    const fss_layout_t  *layout,
                    uint8_t             *out,
                    uint64_t             out_cap,
                    uint64_t            *out_len)
{
    uint64_t inlined = sum_local_ptr_lengths(c, layout);
    uint64_t total_data = c->data_size + inlined;
    uint64_t total = 40 + total_data + c->meta_size;
    if (out_len) *out_len = total;
    if (out_cap < total) return -1;

    uint64_t data_off = 40;
    uint64_t meta_off = 40 + total_data;

    /* Header */
    memcpy(out + 0,  &c->id,        8);
    memcpy(out + 8,  &data_off,     8);
    memcpy(out + 16, &total_data,   8);
    memcpy(out + 24, &meta_off,     8);
    memcpy(out + 32, &c->meta_size, 8);

    /* Data verbatim */
    memcpy(out + 40, c->data_ptr, c->data_size);

    /* Inlined fss:local-ptr regions; patch pointer fields in the
     * wire data with their offsets. */
    uint64_t cursor = 40 + c->data_size;
    const uint8_t *src_data = (const uint8_t *)c->data_ptr;
    for (uint32_t i = 0; i < layout->fields_len; i++) {
        const fss_layout_field_t *f = &layout->fields[i];
        if (strcmp(f->encoding, FSS_ENC_LOCAL_PTR) != 0) continue;

        uint32_t len;
        memcpy(&len, src_data + f->length_at, sizeof len);

        /* Read the pointer from the original data; copy that many
         * bytes into the wire blob at `cursor`. */
        void *ptr;
        memcpy(&ptr, src_data + f->byte_offset, sizeof ptr);
        if (ptr && len > 0) {
            memcpy(out + cursor, ptr, len);
        }

        /* Patch the wire data's pointer slot with the offset. */
        memcpy(out + 40 + f->byte_offset, &cursor, sizeof(uint64_t));
        cursor += len;
    }

    /* Meta verbatim */
    memcpy(out + meta_off, c->meta_ptr, c->meta_size);

    return 0;
}

int
fss_carrier_from_wire(const uint8_t       *wire,
                      uint64_t             wire_len,
                      const fss_layout_t  *layout,
                      fss_carrier_t       *out)
{
    if (wire_len < 40) return -1;

    uint64_t id, data_off, total_data, meta_off, meta_size;
    memcpy(&id,         wire + 0,  8);
    memcpy(&data_off,   wire + 8,  8);
    memcpy(&total_data, wire + 16, 8);
    memcpy(&meta_off,   wire + 24, 8);
    memcpy(&meta_size,  wire + 32, 8);

    if (id != layout->id) return -1;     /* layout mismatch */
    if (meta_off + meta_size > wire_len) return -1;
    if (data_off + total_data > wire_len) return -1;

    /* Allocate a data buffer the size the layout expects (not the
     * wire's total_data; inlined ptr-regions are reconstructed below). */
    void *data = calloc(1, layout->data_size);
    if (!data) return -1;

    /* Copy the original data region. */
    memcpy(data, wire + data_off, layout->data_size);

    /* For each fss:local-ptr field, allocate a buffer for the inlined
     * region, copy from wire, and patch the pointer slot. */
    uint8_t *data_b = (uint8_t *)data;
    for (uint32_t i = 0; i < layout->fields_len; i++) {
        const fss_layout_field_t *f = &layout->fields[i];
        if (strcmp(f->encoding, FSS_ENC_LOCAL_PTR) != 0) continue;

        uint32_t len;
        memcpy(&len, data_b + f->length_at, sizeof len);
        uint64_t off;
        memcpy(&off, data_b + f->byte_offset, sizeof off);

        if (len > 0 && off + len <= wire_len) {
            uint8_t *buf = malloc(len);
            if (!buf) { /* leak the others; caller frees outer */ free(data); return -1; }
            memcpy(buf, wire + off, len);
            memcpy(data_b + f->byte_offset, &buf, sizeof(void *));
        } else {
            void *nullp = NULL;
            memcpy(data_b + f->byte_offset, &nullp, sizeof(void *));
        }
    }

    out->id        = id;
    out->data_ptr  = data;
    out->data_size = layout->data_size;
    out->meta_ptr  = (void *)layout->meta_bytes;
    out->meta_size = layout->meta_bytes_len;
    return 0;
}
