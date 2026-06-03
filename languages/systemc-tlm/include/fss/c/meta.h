/*
 * fss/c/meta.h — carrier-agnostic meta resolver for the C language.
 *
 * Path B of the consumption model (docs/spec/05-abi-conventions.md §"Consuming
 * a carrier's fields"): a receiver that does NOT recognise carrier->id walks
 * the carrier's CBOR meta once to resolve a field's byte_offset/byte_size by
 * qname, caching the result keyed by (id, qname) so later lookups are O(1).
 *
 * This is protocol-INDEPENDENT — one piece of code per language, not per
 * carrier.  It is the generic resolver of docs/design/open-issues.md §10; the
 * SystemC receiver is its first consumer.
 *
 * It decodes only the closed CBOR profile that tools/fss_compile.py emits:
 * definite-length arrays and maps, text strings (major 3), unsigned ints
 * (major 0), and booleans (major 7).  It is read-only and bounded by the
 * meta size; malformed input fails the lookup rather than reading past the
 * buffer.  Sub-meta entries (no byte_offset/byte_size) are skipped.
 */
#ifndef FSS_C_META_H
#define FSS_C_META_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve `qname` in the CBOR `meta` (meta_size bytes).  On success writes
 * byte_offset/byte_size and returns 1; returns 0 if the qname is absent, the
 * entry is a sub-meta (no data bytes), or the meta is malformed. */
int fss_meta_find(const void *meta, uint64_t meta_size, const char *qname,
                  uint32_t *byte_offset, uint32_t *byte_size);

/* A small (id, qname) → (offset, size) cache over fss_meta_find, so repeated
 * lookups for the same carrier are O(1).  Caller supplies the cache; it holds
 * a fixed number of entries (older entries evicted).  Not thread-safe; one
 * cache per consuming thread/endpoint. */
typedef struct fss_meta_cache fss_meta_cache_t;

fss_meta_cache_t *fss_meta_cache_create(void);
void              fss_meta_cache_destroy(fss_meta_cache_t *cache);

/* As fss_meta_find, but consults/updates the cache under key (id, qname). */
int fss_meta_resolve(fss_meta_cache_t *cache, uint64_t id,
                     const void *meta, uint64_t meta_size, const char *qname,
                     uint32_t *byte_offset, uint32_t *byte_size);

#ifdef __cplusplus
}
#endif
#endif /* FSS_C_META_H */
