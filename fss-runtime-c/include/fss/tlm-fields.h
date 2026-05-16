/*
 * fss/tlm-fields.h — typed accessors for fss-community:tlm-fields.
 */

#ifndef FSS_TLM_FIELDS_H
#define FSS_TLM_FIELDS_H

#include "fss/bag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* qname: "fss-community:tlm-fields/address" */
typedef struct fss_tlm_address {
    const char *space;       /* "" for default */
    uint64_t    offset;
} fss_tlm_address_t;

int  fss_bag_set_tlm_address(fss_bag_t *b, const fss_tlm_address_t *v);
bool fss_bag_get_tlm_address(const fss_bag_t *b, fss_tlm_address_t *out);

/* qname: "fss-community:tlm-fields/size" */
typedef struct fss_tlm_size {
    uint64_t bytes;
} fss_tlm_size_t;

int  fss_bag_set_tlm_size(fss_bag_t *b, const fss_tlm_size_t *v);
bool fss_bag_get_tlm_size(const fss_bag_t *b, fss_tlm_size_t *out);

/* qname: "fss-community:tlm-fields/direction" */
typedef enum fss_tlm_direction {
    FSS_TLM_DIRECTION_READ  = 0,
    FSS_TLM_DIRECTION_WRITE = 1,
} fss_tlm_direction_t;

int  fss_bag_set_tlm_direction(fss_bag_t *b, fss_tlm_direction_t v);
bool fss_bag_get_tlm_direction(const fss_bag_t *b, fss_tlm_direction_t *out);

/* qname: "fss-community:tlm-fields/payload" — bytes carried inline. */
int  fss_bag_set_tlm_payload(fss_bag_t *b, const uint8_t *data, size_t len);
bool fss_bag_get_tlm_payload(const fss_bag_t *b,
                             const uint8_t **out_data, size_t *out_len);

#ifdef __cplusplus
}
#endif
#endif
