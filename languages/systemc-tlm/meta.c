/*
 * meta.c — implementation of the carrier-agnostic C meta resolver (fss/c/meta.h).
 *
 * A minimal reader for the closed CBOR profile tools/fss_compile.py emits.
 * The meta is a definite-length array of definite-length maps; each map has
 * tstr keys ("qname", "wire", "byte_offset", "byte_size", "layout", ...) and
 * values that are tstr / uint / bool / (for submeta) a nested array.  We only
 * need to locate the map whose "qname" matches and read its "byte_offset" /
 * "byte_size" uints — but we must skip every value type to walk maps reliably.
 */
#include "fss/c/meta.h"

#include <stdlib.h>
#include <string.h>

/* ---- bounded CBOR cursor ------------------------------------------------ */

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    int            ok;     /* cleared on any malformed/out-of-bounds read */
} cur_t;

static uint8_t cur_byte(cur_t *c) {
    if (c->p >= c->end) { c->ok = 0; return 0; }
    return *c->p++;
}

/* Read a CBOR head: major type + argument (definite forms only). */
static void read_head(cur_t *c, int *major, uint64_t *arg) {
    uint8_t ib = cur_byte(c);
    if (!c->ok) return;
    *major = (ib >> 5) & 0x07;
    uint8_t ai = ib & 0x1f;
    if (ai < 24) {
        *arg = ai;
    } else if (ai == 24) {
        *arg = cur_byte(c);
    } else if (ai == 25) {
        uint64_t hi = cur_byte(c), lo = cur_byte(c);
        *arg = (hi << 8) | lo;
    } else if (ai == 26) {
        uint64_t v = 0;
        for (int i = 0; i < 4; ++i) v = (v << 8) | cur_byte(c);
        *arg = v;
    } else if (ai == 27) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | cur_byte(c);
        *arg = v;
    } else {
        c->ok = 0;   /* indefinite / reserved — not in the profile */
    }
}

/* Skip one complete data item (any profile type). */
static void skip_item(cur_t *c) {
    int major; uint64_t arg;
    read_head(c, &major, &arg);
    if (!c->ok) return;
    switch (major) {
        case 0: case 1:            /* uint / negint — value in arg */
        case 7:                    /* simple/bool/float-by-ai — no payload here */
            return;
        case 2: case 3:            /* bstr / tstr — arg bytes follow */
            if ((uint64_t)(c->end - c->p) < arg) { c->ok = 0; return; }
            c->p += arg;
            return;
        case 4:                    /* array of arg items */
            for (uint64_t i = 0; i < arg && c->ok; ++i) skip_item(c);
            return;
        case 5:                    /* map of arg pairs */
            for (uint64_t i = 0; i < arg && c->ok; ++i) { skip_item(c); skip_item(c); }
            return;
        default:
            c->ok = 0;
            return;
    }
}

/* If the cursor is at a tstr, compare it to s (no allocation) and advance
 * past it; sets *match.  If not a tstr, fail. */
static void match_tstr(cur_t *c, const char *s, int *match) {
    int major; uint64_t arg;
    const uint8_t *save = c->p;
    read_head(c, &major, &arg);
    if (!c->ok || major != 3) { c->ok = 0; (void)save; return; }
    if ((uint64_t)(c->end - c->p) < arg) { c->ok = 0; return; }
    size_t n = strlen(s);
    *match = (arg == (uint64_t)n) && (memcmp(c->p, s, n) == 0);
    c->p += arg;
}

/* Read a uint item into out (must be major 0). */
static void read_uint(cur_t *c, uint64_t *out) {
    int major; uint64_t arg;
    read_head(c, &major, &arg);
    if (!c->ok || major != 0) { c->ok = 0; return; }
    *out = arg;
}

/* ---- fss_meta_find ------------------------------------------------------ */

int fss_meta_find(const void *meta, uint64_t meta_size, const char *qname,
                  uint32_t *byte_offset, uint32_t *byte_size)
{
    if (!meta || !qname) return 0;
    cur_t c = { (const uint8_t *)meta, (const uint8_t *)meta + meta_size, 1 };

    int major; uint64_t n_entries;
    read_head(&c, &major, &n_entries);
    if (!c.ok || major != 4) return 0;          /* top level must be an array */

    for (uint64_t e = 0; e < n_entries && c.ok; ++e) {
        int emajor; uint64_t n_pairs;
        read_head(&c, &emajor, &n_pairs);
        if (!c.ok || emajor != 5) return 0;     /* each entry is a map */

        int      found_qname = 0;
        int      have_off = 0, have_size = 0;
        uint64_t off = 0, size = 0;

        for (uint64_t k = 0; k < n_pairs && c.ok; ++k) {
            /* key is a tstr; dispatch on which one */
            int major2; uint64_t klen;
            const uint8_t *kp = c.p;
            read_head(&c, &major2, &klen);
            if (!c.ok || major2 != 3) return 0;
            if ((uint64_t)(c.end - c.p) < klen) return 0;
            const char *key = (const char *)c.p;
            c.p += klen;

            if (klen == 5 && memcmp(key, "qname", 5) == 0) {
                int m = 0;
                match_tstr(&c, qname, &m);
                found_qname = m;
            } else if (klen == 11 && memcmp(key, "byte_offset", 11) == 0) {
                read_uint(&c, &off);  have_off = c.ok;
            } else if (klen == 9 && memcmp(key, "byte_size", 9) == 0) {
                read_uint(&c, &size); have_size = c.ok;
            } else {
                skip_item(&c);        /* wire / version / layout / attrs / submeta */
            }
            (void)kp;
        }

        if (c.ok && found_qname) {
            /* sub-meta entries have no byte_offset/byte_size — not a data field */
            if (!have_off || !have_size) return 0;
            if (byte_offset) *byte_offset = (uint32_t)off;
            if (byte_size)   *byte_size   = (uint32_t)size;
            return 1;
        }
    }
    return 0;
}

/* ---- (id, qname) cache -------------------------------------------------- */

#define FSS_META_CACHE_SLOTS 64

typedef struct {
    int      used;
    uint64_t id;
    char     qname[64];
    uint32_t off;
    uint32_t size;
} cache_slot;

struct fss_meta_cache {
    cache_slot slots[FSS_META_CACHE_SLOTS];
    unsigned   next;   /* round-robin eviction cursor */
};

fss_meta_cache_t *fss_meta_cache_create(void) {
    return (fss_meta_cache_t *)calloc(1, sizeof(struct fss_meta_cache));
}

void fss_meta_cache_destroy(fss_meta_cache_t *cache) { free(cache); }

int fss_meta_resolve(fss_meta_cache_t *cache, uint64_t id,
                     const void *meta, uint64_t meta_size, const char *qname,
                     uint32_t *byte_offset, uint32_t *byte_size)
{
    if (!qname) return 0;
    size_t qn = strlen(qname);

    if (cache) {
        for (unsigned i = 0; i < FSS_META_CACHE_SLOTS; ++i) {
            cache_slot *s = &cache->slots[i];
            if (s->used && s->id == id && strncmp(s->qname, qname, sizeof(s->qname)) == 0) {
                if (byte_offset) *byte_offset = s->off;
                if (byte_size)   *byte_size   = s->size;
                return 1;
            }
        }
    }

    uint32_t off = 0, size = 0;
    if (!fss_meta_find(meta, meta_size, qname, &off, &size)) return 0;

    if (cache && qn < sizeof(((cache_slot *)0)->qname)) {
        cache_slot *s = &cache->slots[cache->next];
        cache->next = (cache->next + 1) % FSS_META_CACHE_SLOTS;
        s->used = 1; s->id = id; s->off = off; s->size = size;
        memcpy(s->qname, qname, qn + 1);
    }

    if (byte_offset) *byte_offset = off;
    if (byte_size)   *byte_size   = size;
    return 1;
}
