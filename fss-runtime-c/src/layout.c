/*
 * layout.c — layout builder and lookup.
 */

#include "fss/layout.h"

#include <stdlib.h>
#include <string.h>

struct fss_layout_builder {
    fss_layout_field_t *fields;
    uint32_t            fields_len;
    uint32_t            fields_cap;
    uint32_t            cursor;       /* next byte_offset */
};

static uint64_t
fnv1a_64(const void *data, size_t len, uint64_t seed)
{
    const uint8_t *p = data;
    uint64_t       h = seed ? seed : 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

fss_layout_builder_t *
fss_layout_builder_create(void)
{
    return calloc(1, sizeof(fss_layout_builder_t));
}

void
fss_layout_builder_destroy(fss_layout_builder_t *b)
{
    if (!b) return;
    free(b->fields);
    free(b);
}

int
fss_layout_builder_add(fss_layout_builder_t *b,
                       fss_qname_t qname,
                       const char *version,
                       const char *encoding,
                       uint32_t    byte_size)
{
    if (b->fields_len >= b->fields_cap) {
        uint32_t            new_cap = b->fields_cap ? b->fields_cap * 2 : 4;
        fss_layout_field_t *grow    = realloc(b->fields, new_cap * sizeof *grow);
        if (!grow) return -1;
        b->fields     = grow;
        b->fields_cap = new_cap;
    }
    int slot = (int)b->fields_len;
    b->fields[slot] = (fss_layout_field_t){
        .qname       = qname,
        .version     = version,
        .encoding    = encoding,
        .byte_offset = b->cursor,
        .byte_size   = byte_size,
    };
    b->fields_len++;
    b->cursor += byte_size;
    return slot;
}

void
fss_layout_builder_pad_to(fss_layout_builder_t *b, uint32_t align)
{
    if (align == 0) return;
    uint32_t r = b->cursor & (align - 1);
    if (r) b->cursor += (align - r);
}

fss_layout_t *
fss_layout_builder_build(fss_layout_builder_t *b)
{
    fss_layout_t *l = calloc(1, sizeof *l);
    if (!l) { fss_layout_builder_destroy(b); return NULL; }

    uint64_t h = 0;
    for (uint32_t i = 0; i < b->fields_len; i++) {
        const fss_layout_field_t *f = &b->fields[i];
        h = fnv1a_64(f->qname,    strlen(f->qname),    h);
        h = fnv1a_64(f->version,  strlen(f->version),  h);
        h = fnv1a_64(f->encoding, strlen(f->encoding), h);
        h = fnv1a_64(&f->byte_offset, sizeof f->byte_offset, h);
        h = fnv1a_64(&f->byte_size,   sizeof f->byte_size,   h);
    }

    l->id           = h;
    l->fields       = b->fields;
    l->fields_len   = b->fields_len;
    l->payload_size = b->cursor;
    l->owned_fields = true;

    b->fields = NULL;             /* transferred */
    fss_layout_builder_destroy(b);
    return l;
}

void
fss_layout_destroy(fss_layout_t *l)
{
    if (!l) return;
    if (l->owned_fields) free((void *)l->fields);
    free(l);
}

int
fss_layout_slot_of(const fss_layout_t *l, fss_qname_t qname)
{
    for (uint32_t i = 0; i < l->fields_len; i++) {
        if (l->fields[i].qname == qname) return (int)i;
    }
    return -1;
}
