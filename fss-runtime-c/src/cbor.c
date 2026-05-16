/*
 * cbor.c — CBOR encode/decode for fss_bag_t.
 *
 * Wire shape (matches cddl/fss-bag.cddl, default schema-version):
 *
 *   bag = { "fields": [* field] }
 *   field = {
 *       "qname":    tstr,
 *       "version":  tstr,
 *       "encoding": tstr,
 *       "bytes":    bstr,
 *   }
 *
 * Uses tinycbor.  Map keys are short text strings to keep the on-wire
 * representation cheap; future versions could switch to integer keys
 * for further compression.
 */

#include "fss/cbor.h"
#include <cbor.h>
#include <string.h>
#include <stdlib.h>

/* ---- encode ------------------------------------------------------------ */

static CborError
encode_field(CborEncoder *out, const fss_bag_field_t *f)
{
    CborEncoder m;
    CborError err;
    err = cbor_encoder_create_map(out, &m, 4);
    if (err != CborNoError) return err;

    err = cbor_encode_text_stringz(&m, "qname");
    if (err) return err;
    err = cbor_encode_text_stringz(&m, f->qname);
    if (err) return err;

    err = cbor_encode_text_stringz(&m, "version");
    if (err) return err;
    err = cbor_encode_text_stringz(&m, f->version);
    if (err) return err;

    err = cbor_encode_text_stringz(&m, "encoding");
    if (err) return err;
    err = cbor_encode_text_stringz(&m, f->encoding);
    if (err) return err;

    err = cbor_encode_text_stringz(&m, "bytes");
    if (err) return err;
    err = cbor_encode_byte_string(&m, f->bytes, f->bytes_len);
    if (err) return err;

    return cbor_encoder_close_container(out, &m);
}

int
fss_bag_encode_cbor(const fss_bag_t *bag,
                    uint8_t         *out,
                    size_t           out_cap,
                    size_t          *out_len)
{
    CborEncoder root, bag_map, fields_arr;
    CborError err;

    cbor_encoder_init(&root, out, out_cap, 0);

    err = cbor_encoder_create_map(&root, &bag_map, 1);
    if (err) goto out;

    err = cbor_encode_text_stringz(&bag_map, "fields");
    if (err) goto out;

    err = cbor_encoder_create_array(&bag_map, &fields_arr, fss_bag_count(bag));
    if (err) goto out;

    for (size_t i = 0; i < fss_bag_count(bag); i++) {
        err = encode_field(&fields_arr, fss_bag_field(bag, i));
        if (err && err != CborErrorOutOfMemory) goto out;
    }

    err = cbor_encoder_close_container(&bag_map, &fields_arr);
    if (err && err != CborErrorOutOfMemory) goto out;

    err = cbor_encoder_close_container(&root, &bag_map);
    if (err && err != CborErrorOutOfMemory) goto out;

    if (err == CborErrorOutOfMemory) {
        *out_len = cbor_encoder_get_extra_bytes_needed(&root) + out_cap;
        return -1;
    }

    *out_len = cbor_encoder_get_buffer_size(&root, out);
    return 0;

out:
    *out_len = 0;
    return -1;
}

/* ---- decode ------------------------------------------------------------ */

/* Copy a CBOR text string out of the parser into a heap-allocated
 * NUL-terminated buffer.  Caller frees. */
static char *
copy_tstr(CborValue *v)
{
    if (!cbor_value_is_text_string(v)) return NULL;
    size_t len;
    if (cbor_value_get_string_length(v, &len) != CborNoError) return NULL;
    char *buf = malloc(len + 1);
    if (!buf) return NULL;
    size_t actual = len + 1;
    if (cbor_value_copy_text_string(v, buf, &actual, NULL) != CborNoError) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    return buf;
}

static int
decode_field(CborValue *field_iter, fss_bag_t *bag)
{
    if (!cbor_value_is_map(field_iter)) return -1;

    char     *qname    = NULL;
    char     *version  = NULL;
    char     *encoding = NULL;
    uint8_t  *bytes    = NULL;
    size_t    bytes_len = 0;
    int       rc = -1;

    CborValue v;

    if (cbor_value_map_find_value(field_iter, "qname", &v) != CborNoError)
        goto cleanup;
    qname = copy_tstr(&v);

    if (cbor_value_map_find_value(field_iter, "version", &v) != CborNoError)
        goto cleanup;
    version = copy_tstr(&v);

    if (cbor_value_map_find_value(field_iter, "encoding", &v) != CborNoError)
        goto cleanup;
    encoding = copy_tstr(&v);

    if (cbor_value_map_find_value(field_iter, "bytes", &v) != CborNoError)
        goto cleanup;
    if (cbor_value_is_byte_string(&v)) {
        size_t bl;
        if (cbor_value_get_string_length(&v, &bl) != CborNoError) goto cleanup;
        bytes = malloc(bl ? bl : 1);
        if (!bytes) goto cleanup;
        size_t actual = bl;
        if (cbor_value_copy_byte_string(&v, bytes, &actual, NULL) != CborNoError)
            goto cleanup;
        bytes_len = bl;
    }

    if (cbor_value_advance(field_iter) != CborNoError) goto cleanup;

    if (!qname || !version || !encoding) goto cleanup;

    if (fss_bag_add_copy(bag, qname, version, encoding,
                         bytes, bytes_len) != 0) goto cleanup;

    rc = 0;

cleanup:
    free(qname); free(version); free(encoding); free(bytes);
    return rc;
}

int
fss_bag_decode_cbor(const uint8_t *bytes,
                    size_t         len,
                    fss_bag_t     *bag)
{
    CborParser parser;
    CborValue  root;
    if (cbor_parser_init(bytes, len, 0, &parser, &root) != CborNoError)
        return -1;
    if (!cbor_value_is_map(&root)) return -1;

    /* Find "fields" */
    CborValue fields_val;
    if (cbor_value_map_find_value(&root, "fields", &fields_val) != CborNoError)
        return -1;
    if (!cbor_value_is_array(&fields_val)) return -1;

    CborValue field_iter;
    if (cbor_value_enter_container(&fields_val, &field_iter) != CborNoError)
        return -1;

    while (!cbor_value_at_end(&field_iter)) {
        if (decode_field(&field_iter, bag) != 0) return -1;
    }

    return 0;
}
