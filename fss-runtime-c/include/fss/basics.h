/*
 * fss/basics.h — typed accessors for fss-community:basics descriptors.
 *
 * What `fss-gen-typed-c` would emit for the descriptor package
 * `interface-examples/fss-basics.cddl`.  Hand-written here for the
 * PoC; replace with codegen output when available.
 */

#ifndef FSS_BASICS_H
#define FSS_BASICS_H

#include "fss/bag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* qname: "fss-community:basics/identity" */
typedef struct fss_basics_identity {
    const char *name;        /* required, NUL-terminated, lifetime ≥ bag */
    const char *version;     /* required */
    const char *vendor;      /* optional, NULL if absent */
    const char **tags;       /* optional list, NULL if absent */
    size_t      tags_len;
} fss_basics_identity_t;

int  fss_bag_set_basics_identity(fss_bag_t *b, const fss_basics_identity_t *v);
bool fss_bag_get_basics_identity(const fss_bag_t *b, fss_basics_identity_t *out);

/* qname: "fss-community:basics/time" */
typedef struct fss_basics_time {
    double   seconds;
    uint64_t step;
} fss_basics_time_t;

int  fss_bag_set_basics_time(fss_bag_t *b, const fss_basics_time_t *v);
bool fss_bag_get_basics_time(const fss_bag_t *b, fss_basics_time_t *out);

/* qname: "fss-community:basics/status" */
typedef enum fss_basics_status {
    FSS_BASICS_STATUS_OK            = 0,
    FSS_BASICS_STATUS_DECODE_ERROR  = 1,
    FSS_BASICS_STATUS_SLAVE_ERROR   = 2,
    FSS_BASICS_STATUS_TIMEOUT       = 3,
    FSS_BASICS_STATUS_CANCELLED     = 4,
    FSS_BASICS_STATUS_UNSUPPORTED   = 5,
    FSS_BASICS_STATUS_OTHER         = 6,
} fss_basics_status_t;

int  fss_bag_set_basics_status(fss_bag_t *b, fss_basics_status_t v);
bool fss_bag_get_basics_status(const fss_bag_t *b, fss_basics_status_t *out);

/* String form for human-readable output. */
const char *fss_basics_status_str(fss_basics_status_t v);

#ifdef __cplusplus
}
#endif
#endif
