#include "fss/discovery.h"
#include <string.h>

#define STREAM_QNAME  "fss-community:discovery/stream"
#define VERSION       "0.1.0"
#define ENC_RAW       "raw"

int
fss_bag_add_disc_stream(fss_bag_t *b, const fss_disc_stream_t *v)
{
    return fss_bag_add(b, STREAM_QNAME, VERSION, ENC_RAW, v, sizeof *v);
}

size_t
fss_bag_visit_disc_streams(const fss_bag_t *b,
                           fss_disc_stream_visitor_t cb, void *ctx)
{
    size_t n = 0;
    for (size_t i = 0; i < fss_bag_count(b); i++) {
        const fss_bag_field_t *f = fss_bag_field(b, i);
        if (strcmp(f->qname, STREAM_QNAME) != 0) continue;
        if (f->bytes_len != sizeof(fss_disc_stream_t))  continue;
        fss_disc_stream_t s;
        memcpy(&s, f->bytes, sizeof s);
        n++;
        if (!cb(ctx, &s)) break;
    }
    return n;
}
