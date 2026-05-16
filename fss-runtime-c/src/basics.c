#include "fss/basics.h"
#include <string.h>

#define IDENTITY_QNAME  "fss-community:basics/identity"
#define TIME_QNAME      "fss-community:basics/time"
#define STATUS_QNAME    "fss-community:basics/status"
#define VERSION         "0.1.0"
#define ENCODING_RAW    "raw"

/* ---- identity ---------------------------------------------------------- */

int
fss_bag_set_basics_identity(fss_bag_t *b, const fss_basics_identity_t *v)
{
    return fss_bag_add(b, IDENTITY_QNAME, VERSION, ENCODING_RAW,
                       v, sizeof *v);
}

bool
fss_bag_get_basics_identity(const fss_bag_t *b, fss_basics_identity_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, IDENTITY_QNAME);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}

/* ---- time -------------------------------------------------------------- */

int
fss_bag_set_basics_time(fss_bag_t *b, const fss_basics_time_t *v)
{
    return fss_bag_add(b, TIME_QNAME, VERSION, ENCODING_RAW, v, sizeof *v);
}

bool
fss_bag_get_basics_time(const fss_bag_t *b, fss_basics_time_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, TIME_QNAME);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}

/* ---- status ------------------------------------------------------------ */

int
fss_bag_set_basics_status(fss_bag_t *b, fss_basics_status_t v)
{
    uint32_t buf = (uint32_t)v;
    return fss_bag_add(b, STATUS_QNAME, VERSION, ENCODING_RAW,
                       &buf, sizeof buf);
}

bool
fss_bag_get_basics_status(const fss_bag_t *b, fss_basics_status_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, STATUS_QNAME);
    if (!f || f->bytes_len != sizeof(uint32_t)) return false;
    uint32_t v;
    memcpy(&v, f->bytes, sizeof v);
    *out = (fss_basics_status_t)v;
    return true;
}

const char *
fss_basics_status_str(fss_basics_status_t v)
{
    switch (v) {
    case FSS_BASICS_STATUS_OK:           return "ok";
    case FSS_BASICS_STATUS_DECODE_ERROR: return "decode-error";
    case FSS_BASICS_STATUS_SLAVE_ERROR:  return "slave-error";
    case FSS_BASICS_STATUS_TIMEOUT:      return "timeout";
    case FSS_BASICS_STATUS_CANCELLED:    return "cancelled";
    case FSS_BASICS_STATUS_UNSUPPORTED:  return "unsupported";
    default:                              return "other";
    }
}
