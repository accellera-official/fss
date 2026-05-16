/*
 * bag.c — fss_bag_t implementation.
 */

#include "fss/bag.h"
#include <stdlib.h>
#include <string.h>

/* ---- helpers ----------------------------------------------------------- */

static int
ensure_fields_cap(fss_bag_t *b, size_t needed)
{
    if (b->fields_cap >= needed) return 0;

    size_t newcap = b->fields_cap ? b->fields_cap * 2 : 4;
    while (newcap < needed) newcap *= 2;

    fss_bag_field_t *nf;
    if (b->fields_heap) {
        /* Buffer is already heap-owned — realloc in place. */
        nf = realloc(b->fields, newcap * sizeof *nf);
    } else {
        /* Buffer is caller-owned (stack-resident).  Allocate fresh
         * and copy; don't free the original. */
        nf = malloc(newcap * sizeof *nf);
        if (nf && b->fields_len) {
            memcpy(nf, b->fields, b->fields_len * sizeof *nf);
        }
    }
    if (!nf) return -1;
    b->fields      = nf;
    b->fields_cap  = newcap;
    b->fields_heap = true;
    return 0;
}

/* If the realloc moved the arena, walk every field and rebase any
 * pointer that fell inside the old arena range.  This handles
 * `bytes` AND any of qname/version/encoding that was allocated in
 * the arena via fss_bag_add_copy.  Pointers that point outside the
 * old arena (string literals, caller-owned memory) are left alone. */
static void
rebase_pointers(fss_bag_t *b, const uint8_t *old_arena, size_t old_used,
                ptrdiff_t delta)
{
    const uint8_t *old_end = old_arena + old_used;
    for (size_t i = 0; i < b->fields_len; i++) {
        fss_bag_field_t *f = &b->fields[i];
        const uint8_t *p;

        #define REBASE_PTR(field) do {                                    \
            p = (const uint8_t *)f->field;                                \
            if (p && p >= old_arena && p < old_end) {                     \
                f->field = (const void *)(p + delta);                     \
            }                                                             \
        } while (0)
        #define REBASE_STR(field) do {                                    \
            p = (const uint8_t *)f->field;                                \
            if (p && p >= old_arena && p < old_end) {                     \
                f->field = (const char *)(p + delta);                     \
            }                                                             \
        } while (0)

        REBASE_STR(qname);
        REBASE_STR(version);
        REBASE_STR(encoding);
        REBASE_PTR(bytes);

        #undef REBASE_PTR
        #undef REBASE_STR
    }
}

/* Allocate `n` bytes from the bag's arena.  May (re)allocate; uses
 * rebase_pointers() to keep prior pointers valid. */
static void *
arena_alloc(fss_bag_t *b, size_t n)
{
    size_t aligned = (b->arena_used + 7) & ~(size_t)7;
    size_t needed  = aligned + n;

    if (needed > b->arena_cap) {
        size_t newcap = b->arena_cap ? b->arena_cap * 2 : 256;
        while (newcap < needed) newcap *= 2;

        uint8_t *old_arena = b->arena;
        size_t   old_used  = b->arena_used;
        uint8_t *na;

        if (b->arena_heap) {
            /* Already heap-owned — realloc in place. */
            na = realloc(b->arena, newcap);
        } else {
            /* Caller-owned (stack-resident) — allocate fresh and
             * copy; don't free the original. */
            na = malloc(newcap);
            if (na && old_arena && old_used) {
                memcpy(na, old_arena, old_used);
            }
        }
        if (!na) return NULL;

        if (old_arena && na != old_arena) {
            ptrdiff_t delta = na - old_arena;
            rebase_pointers(b, old_arena, old_used, delta);
        }
        b->arena      = na;
        b->arena_cap  = newcap;
        b->arena_heap = true;
    }

    void *p = b->arena + aligned;
    b->arena_used = aligned + n;
    return p;
}

/* Copy a NUL-terminated string into the arena. */
static const char *
arena_strdup(fss_bag_t *b, const char *s)
{
    size_t len = strlen(s) + 1;
    char *copy = arena_alloc(b, len);
    if (!copy) return NULL;
    memcpy(copy, s, len);
    return copy;
}

/* ---- public API -------------------------------------------------------- */

void
fss_bag_clear(fss_bag_t *b)
{
    if (b->fields_heap) free(b->fields);
    if (b->arena_heap)  free(b->arena);
    memset(b, 0, sizeof *b);
}

void
fss_bag_reset(fss_bag_t *b)
{
    /* Keep the (heap or inline) buffers; just discard contents. */
    b->fields_len = 0;
    b->arena_used = 0;
}

int
fss_bag_add(fss_bag_t  *b,
            const char *qname,
            const char *version,
            const char *encoding,
            const void *bytes,
            size_t      bytes_len)
{
    if (ensure_fields_cap(b, b->fields_len + 1) != 0) return -1;

    void *copy = NULL;
    if (bytes_len > 0) {
        copy = arena_alloc(b, bytes_len);
        if (!copy) return -1;
        memcpy(copy, bytes, bytes_len);
    }

    fss_bag_field_t *f = &b->fields[b->fields_len++];
    f->qname     = qname;
    f->version   = version;
    f->encoding  = encoding;
    f->bytes     = copy;
    f->bytes_len = bytes_len;
    return 0;
}

int
fss_bag_add_copy(fss_bag_t  *b,
                 const char *qname,
                 const char *version,
                 const char *encoding,
                 const void *bytes,
                 size_t      bytes_len)
{
    if (ensure_fields_cap(b, b->fields_len + 1) != 0) return -1;

    /* Add the field FIRST with NULL pointers, then allocate strings.
     * This way the rebase logic in arena_alloc() sees the field's
     * pointer slots and can update them if the arena reallocates
     * during a subsequent allocation. */
    fss_bag_field_t *f = &b->fields[b->fields_len];
    *f = (fss_bag_field_t){0};
    b->fields_len++;

    f->qname    = arena_strdup(b, qname);
    f->version  = arena_strdup(b, version);
    f->encoding = arena_strdup(b, encoding);
    if (!f->qname || !f->version || !f->encoding) return -1;

    if (bytes_len > 0) {
        void *bp = arena_alloc(b, bytes_len);
        if (!bp) return -1;
        memcpy(bp, bytes, bytes_len);
        f->bytes     = bp;
        f->bytes_len = bytes_len;
    }
    return 0;
}

const fss_bag_field_t *
fss_bag_lookup(const fss_bag_t *b, const char *qname)
{
    for (size_t i = b->fields_len; i-- > 0; ) {
        if (strcmp(b->fields[i].qname, qname) == 0) {
            return &b->fields[i];
        }
    }
    return NULL;
}

size_t
fss_bag_count(const fss_bag_t *b) { return b->fields_len; }

const fss_bag_field_t *
fss_bag_field(const fss_bag_t *b, size_t i)
{
    if (i >= b->fields_len) return NULL;
    return &b->fields[i];
}
