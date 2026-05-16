/*
 * fss/discovery.h — typed accessors for fss-community:discovery.
 *
 * Multiple stream entries in one manifest are added by repeated
 * fss_bag_add_disc_stream() calls — duplicate qnames in a bag are
 * permitted by the spec.
 */

#ifndef FSS_DISCOVERY_H
#define FSS_DISCOVERY_H

#include "fss/bag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* qname: "fss-community:discovery/stream" */
typedef struct fss_disc_stream {
    const char *purpose;          /* well-known purpose qname */
    const char *transport_name;   /* per-transport endpoint name */
    const char *direction;        /* "in" / "out" / "bidirectional" */
} fss_disc_stream_t;

int fss_bag_add_disc_stream(fss_bag_t *b, const fss_disc_stream_t *v);

/* Walk all stream entries in a manifest, calling `cb` once per entry.
 * Returns count visited. */
typedef bool (*fss_disc_stream_visitor_t)(void *ctx, const fss_disc_stream_t *s);
size_t fss_bag_visit_disc_streams(const fss_bag_t *b,
                                  fss_disc_stream_visitor_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
