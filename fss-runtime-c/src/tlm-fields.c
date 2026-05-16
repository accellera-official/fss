#include "fss/tlm-fields.h"
#include <string.h>

#define ADDR_QNAME       "fss-community:tlm-fields/address"
#define SIZE_QNAME       "fss-community:tlm-fields/size"
#define DIR_QNAME        "fss-community:tlm-fields/direction"
#define PAYLOAD_QNAME    "fss-community:tlm-fields/payload"
#define VERSION          "0.1.0"
#define ENCODING_RAW     "raw"

/* address ---------------------------------------------------------------- */

int
fss_bag_set_tlm_address(fss_bag_t *b, const fss_tlm_address_t *v)
{
    return fss_bag_add(b, ADDR_QNAME, VERSION, ENCODING_RAW, v, sizeof *v);
}

bool
fss_bag_get_tlm_address(const fss_bag_t *b, fss_tlm_address_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, ADDR_QNAME);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}

/* size ------------------------------------------------------------------- */

int
fss_bag_set_tlm_size(fss_bag_t *b, const fss_tlm_size_t *v)
{
    return fss_bag_add(b, SIZE_QNAME, VERSION, ENCODING_RAW, v, sizeof *v);
}

bool
fss_bag_get_tlm_size(const fss_bag_t *b, fss_tlm_size_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, SIZE_QNAME);
    if (!f || f->bytes_len != sizeof *out) return false;
    memcpy(out, f->bytes, sizeof *out);
    return true;
}

/* direction -------------------------------------------------------------- */

int
fss_bag_set_tlm_direction(fss_bag_t *b, fss_tlm_direction_t v)
{
    uint32_t buf = (uint32_t)v;
    return fss_bag_add(b, DIR_QNAME, VERSION, ENCODING_RAW, &buf, sizeof buf);
}

bool
fss_bag_get_tlm_direction(const fss_bag_t *b, fss_tlm_direction_t *out)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, DIR_QNAME);
    if (!f || f->bytes_len != sizeof(uint32_t)) return false;
    uint32_t v;
    memcpy(&v, f->bytes, sizeof v);
    *out = (fss_tlm_direction_t)v;
    return true;
}

/* payload ---------------------------------------------------------------- */

int
fss_bag_set_tlm_payload(fss_bag_t *b, const uint8_t *data, size_t len)
{
    return fss_bag_add(b, PAYLOAD_QNAME, VERSION, ENCODING_RAW, data, len);
}

bool
fss_bag_get_tlm_payload(const fss_bag_t *b,
                        const uint8_t **out_data, size_t *out_len)
{
    const fss_bag_field_t *f = fss_bag_lookup(b, PAYLOAD_QNAME);
    if (!f) return false;
    *out_data = f->bytes;
    *out_len  = f->bytes_len;
    return true;
}
