/*
 * fss/cbor.h — CBOR encode/decode for fss_bag_t.
 *
 * Implementation lives in src/cbor.c and links against tinycbor.
 * Built only if FSS_FETCH_TINYCBOR=ON at CMake configure time.
 */

#ifndef FSS_CBOR_H
#define FSS_CBOR_H

#include "fss/bag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Encode `bag` as CBOR into `out`, writing at most `out_cap` bytes.
 * On success returns 0 and *out_len holds the bytes written.
 * Returns -1 if the buffer is too small or on encoding error;
 * *out_len then holds the buffer size needed. */
int fss_bag_encode_cbor(const fss_bag_t *bag,
                        uint8_t         *out,
                        size_t           out_cap,
                        size_t          *out_len);

/* Decode CBOR bytes into `bag`.  The bag MUST be empty / cleared on
 * entry.  Strings and bytes are copied into the bag's arena; the
 * caller's `bytes` buffer can be freed after this returns.
 * Returns 0 on success, -1 on parse error. */
int fss_bag_decode_cbor(const uint8_t *bytes,
                        size_t         len,
                        fss_bag_t     *bag);

#ifdef __cplusplus
}
#endif
#endif
