/*
 * layout.c — layout builder, lookup, and CBOR codec.
 */

#include "fss/layout.h"

#include <cbor.h>
#include <stdlib.h>
#include <string.h>

struct fss_layout_builder {
    fss_layout_field_t *fields;
    uint32_t            fields_len;
    uint32_t            fields_cap;
    uint32_t            cursor;       /* next byte_offset */
};

/* ---- FNV-1a-64 ---------------------------------------------------- */

static uint64_t
fnv1a_64(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint64_t       h = 0xcbf29ce484222325ULL;
    while (len--) {
        h ^= *p++;
        h *= 0x100000001b3ULL;
    }
    return h;
}

/* ---- builder ------------------------------------------------------- */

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

static int
add_internal(fss_layout_builder_t *b,
             fss_qname_t qname, const char *version, const char *encoding,
             uint32_t byte_size, bool mutable_)
{
    if (b->fields_len >= b->fields_cap) {
        uint32_t            new_cap = b->fields_cap ? b->fields_cap * 2 : 4;
        fss_layout_field_t *grow    = realloc(b->fields, new_cap * sizeof(*grow));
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
        .mutable_    = mutable_,
    };
    b->fields_len++;
    b->cursor += byte_size;
    return slot;
}

int
fss_layout_builder_add(fss_layout_builder_t *b,
                       fss_qname_t qname, const char *version,
                       const char *encoding, uint32_t byte_size)
{
    return add_internal(b, qname, version, encoding, byte_size, false);
}

int
fss_layout_builder_add_mutable(fss_layout_builder_t *b,
                               fss_qname_t qname, const char *version,
                               const char *encoding, uint32_t byte_size)
{
    return add_internal(b, qname, version, encoding, byte_size, true);
}

int
fss_layout_builder_add_local_ptr(fss_layout_builder_t *b,
                                 fss_qname_t qname, const char *version,
                                 uint32_t length_at)
{
    int slot = add_internal(b, qname, version, FSS_ENC_LOCAL_PTR, 8, false);
    if (slot >= 0) b->fields[slot].length_at = length_at;
    return slot;
}

void
fss_layout_builder_pad_to(fss_layout_builder_t *b, uint32_t align)
{
    if (align == 0) return;
    uint32_t r = b->cursor & (align - 1);
    if (r) b->cursor += (align - r);
}

/* ---- CBOR encode --------------------------------------------------- */
/*
 * Wire shape (deterministic CBOR per RFC 8949 §4.2):
 *
 *   layout = [* layout-field]
 *   layout-field = {
 *     "byte-offset" : uint,
 *     "byte-size"   : uint,
 *     "encoding"    : tstr,
 *     "qname"       : tstr,
 *     "version"     : tstr,
 *     ? "mutable"   : bool      ; omitted when false
 *   }
 *
 * Map keys are emitted in canonical (sorted bytewise) order:
 *   "byte-offset", "byte-size", "encoding", "mutable", "qname", "version"
 *
 * Note: the optional "mutable" key is only present when true.  Per
 * RFC 8949 §4.2 deterministic encoding, optional fields are encoded
 * as omitted when at their default value.  This guarantees two
 * builders producing logically equivalent layouts emit byte-identical
 * CBOR and therefore identical ids.
 */

static CborError
encode_field(CborEncoder *out, const fss_layout_field_t *f)
{
    CborEncoder m;
    CborError   err;
    bool has_attrs = (strcmp(f->encoding, FSS_ENC_LOCAL_PTR) == 0);
    size_t n_keys = 5 + (f->mutable_ ? 1 : 0) + (has_attrs ? 1 : 0);

    err = cbor_encoder_create_map(out, &m, n_keys);
    if (err) return err;

    /* Keys in canonical (sorted bytewise) order:
       attrs, byte-offset, byte-size, encoding, mutable, qname, version */
    if (has_attrs) {
        CborEncoder attrs;
        err = cbor_encode_text_stringz(&m, "attrs");        if (err) return err;
        err = cbor_encoder_create_map(&m, &attrs, 1);       if (err) return err;
        err = cbor_encode_text_stringz(&attrs, "length_at"); if (err) return err;
        err = cbor_encode_uint(&attrs, f->length_at);       if (err) return err;
        err = cbor_encoder_close_container(&m, &attrs);     if (err) return err;
    }

    err = cbor_encode_text_stringz(&m, "byte-offset");  if (err) return err;
    err = cbor_encode_uint(&m, f->byte_offset);          if (err) return err;

    err = cbor_encode_text_stringz(&m, "byte-size");    if (err) return err;
    err = cbor_encode_uint(&m, f->byte_size);            if (err) return err;

    err = cbor_encode_text_stringz(&m, "encoding");     if (err) return err;
    err = cbor_encode_text_stringz(&m, f->encoding);    if (err) return err;

    if (f->mutable_) {
        err = cbor_encode_text_stringz(&m, "mutable");  if (err) return err;
        err = cbor_encode_boolean(&m, true);             if (err) return err;
    }

    err = cbor_encode_text_stringz(&m, "qname");        if (err) return err;
    err = cbor_encode_text_stringz(&m, f->qname);       if (err) return err;

    err = cbor_encode_text_stringz(&m, "version");      if (err) return err;
    err = cbor_encode_text_stringz(&m, f->version);     if (err) return err;

    return cbor_encoder_close_container(out, &m);
}

int
fss_layout_encode_cbor(const fss_layout_t *l,
                       uint8_t *out, uint64_t out_cap, uint64_t *out_len)
{
    CborEncoder root, arr;
    CborError   err;

    cbor_encoder_init(&root, out, out_cap, 0);
    err = cbor_encoder_create_array(&root, &arr, l->fields_len);
    if (err && err != CborErrorOutOfMemory) goto out;

    for (uint32_t i = 0; i < l->fields_len; i++) {
        err = encode_field(&arr, &l->fields[i]);
        if (err && err != CborErrorOutOfMemory) goto out;
    }

    err = cbor_encoder_close_container(&root, &arr);
    if (err && err != CborErrorOutOfMemory) goto out;

out:
    {
        size_t needed = cbor_encoder_get_buffer_size(&root, out);
        size_t extra  = cbor_encoder_get_extra_bytes_needed(&root);
        *out_len = needed + extra;
    }
    return (err == CborNoError) ? 0 : -1;
}

/* ---- CBOR decode --------------------------------------------------- */

static int
decode_field(CborValue *it, fss_layout_field_t *f)
{
    if (!cbor_value_is_map(it)) return -1;
    CborValue m;
    if (cbor_value_enter_container(it, &m) != CborNoError) return -1;

    f->mutable_ = false;

    while (!cbor_value_at_end(&m)) {
        if (!cbor_value_is_text_string(&m)) return -1;
        char  *key = NULL; size_t klen = 0;
        if (cbor_value_dup_text_string(&m, &key, &klen, &m) != CborNoError) return -1;

        if (strcmp(key, "qname") == 0) {
            char *s = NULL; size_t sl = 0;
            if (cbor_value_dup_text_string(&m, &s, &sl, &m) != CborNoError) { free(key); return -1; }
            f->qname = fss_intern(s);
            free(s);
        } else if (strcmp(key, "version") == 0) {
            char *s = NULL; size_t sl = 0;
            if (cbor_value_dup_text_string(&m, &s, &sl, &m) != CborNoError) { free(key); return -1; }
            f->version = strdup(s);     /* leaked into layout — acceptable for now */
            free(s);
        } else if (strcmp(key, "encoding") == 0) {
            char *s = NULL; size_t sl = 0;
            if (cbor_value_dup_text_string(&m, &s, &sl, &m) != CborNoError) { free(key); return -1; }
            f->encoding = strdup(s);
            free(s);
        } else if (strcmp(key, "byte-offset") == 0) {
            uint64_t u = 0;
            if (cbor_value_get_uint64(&m, &u) != CborNoError) { free(key); return -1; }
            f->byte_offset = (uint32_t)u;
            cbor_value_advance(&m);
        } else if (strcmp(key, "byte-size") == 0) {
            uint64_t u = 0;
            if (cbor_value_get_uint64(&m, &u) != CborNoError) { free(key); return -1; }
            f->byte_size = (uint32_t)u;
            cbor_value_advance(&m);
        } else if (strcmp(key, "mutable") == 0) {
            bool b = false;
            if (cbor_value_get_boolean(&m, &b) != CborNoError) { free(key); return -1; }
            f->mutable_ = b;
            cbor_value_advance(&m);
        } else if (strcmp(key, "attrs") == 0) {
            CborValue attrs;
            if (cbor_value_enter_container(&m, &attrs) != CborNoError) { free(key); return -1; }
            while (!cbor_value_at_end(&attrs)) {
                char *k = NULL; size_t kl = 0;
                if (cbor_value_dup_text_string(&attrs, &k, &kl, &attrs) != CborNoError) { free(key); return -1; }
                if (strcmp(k, "length_at") == 0) {
                    uint64_t u = 0;
                    cbor_value_get_uint64(&attrs, &u);
                    f->length_at = (uint32_t)u;
                }
                cbor_value_advance(&attrs);
                free(k);
            }
            cbor_value_leave_container(&m, &attrs);
        } else {
            cbor_value_advance(&m);
        }
        free(key);
    }
    if (cbor_value_leave_container(it, &m) != CborNoError) return -1;
    return 0;
}

fss_layout_t *
fss_layout_decode_cbor(const uint8_t *bytes, uint64_t len)
{
    CborParser p;
    CborValue  it;
    if (cbor_parser_init(bytes, len, 0, &p, &it) != CborNoError) return NULL;
    if (!cbor_value_is_array(&it)) return NULL;

    size_t n = 0;
    cbor_value_get_array_length(&it, &n);

    fss_layout_t       *l      = calloc(1, sizeof *l);
    fss_layout_field_t *fields = calloc(n, sizeof *fields);
    uint8_t            *cache  = malloc(len);
    if (!l || !fields || !cache) { free(l); free(fields); free(cache); return NULL; }
    memcpy(cache, bytes, len);

    CborValue arr;
    cbor_value_enter_container(&it, &arr);

    uint32_t cursor = 0;
    for (size_t i = 0; i < n; i++) {
        if (decode_field(&arr, &fields[i]) != 0) {
            free(l); free(fields); free(cache); return NULL;
        }
        uint32_t end = fields[i].byte_offset + fields[i].byte_size;
        if (end > cursor) cursor = end;
    }

    l->id           = fnv1a_64(bytes, len);
    l->fields       = fields;
    l->fields_len   = (uint32_t)n;
    l->data_size    = cursor;
    l->meta_bytes   = cache;
    l->meta_bytes_len = len;
    l->owned_fields = true;
    l->owned_meta   = true;
    return l;
}

/* ---- builder finalisation ----------------------------------------- */

fss_layout_t *
fss_layout_builder_build(fss_layout_builder_t *b)
{
    fss_layout_t *l = calloc(1, sizeof *l);
    if (!l) { fss_layout_builder_destroy(b); return NULL; }

    l->fields       = b->fields;
    l->fields_len   = b->fields_len;
    l->data_size    = b->cursor;
    l->owned_fields = true;

    /* Encode the layout as canonical CBOR.  Allocate generously, then
     * shrink to actual size.  Estimate: ~80 bytes per field is plenty
     * (60 for keys + small ints, 20 slack for longer qnames). */
    uint64_t cap = 64 + 128 * (uint64_t)l->fields_len;
    uint8_t *meta = malloc(cap);
    if (!meta) { goto fail_meta; }

    uint64_t actual = 0;
    while (fss_layout_encode_cbor(l, meta, cap, &actual) != 0) {
        cap = actual + 64;
        uint8_t *grow = realloc(meta, cap);
        if (!grow) { free(meta); goto fail_meta; }
        meta = grow;
    }

    l->meta_bytes     = meta;
    l->meta_bytes_len = actual;
    l->owned_meta     = true;
    l->id             = fnv1a_64(meta, actual);

    b->fields = NULL;                          /* transferred to layout */
    fss_layout_builder_destroy(b);
    return l;

fail_meta:
    /* l->fields aliases b->fields; let the builder destroy free it. */
    free(l);
    fss_layout_builder_destroy(b);
    return NULL;
}

void
fss_layout_destroy(fss_layout_t *l)
{
    if (!l) return;
    if (l->owned_fields) free((void *)l->fields);
    if (l->owned_meta)   free((void *)l->meta_bytes);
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
