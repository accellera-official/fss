/*
 * test_cbor.c — round-trip a bag through CBOR encode + decode.
 */

#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/cbor.h>
#include <fss/tlm-fields.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    fss_bag_t src = {0};
    fss_basics_identity_t id = {
        .name    = "cpu0",
        .version = "0.1.0",
    };
    fss_basics_time_t t = { .seconds = 1.5, .step = 42 };
    fss_tlm_address_t a = { .space = "system", .offset = 0xdeadbeefULL };
    fss_tlm_size_t    z = { .bytes  = 16 };
    uint8_t           data[16] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 };

    fss_bag_set_basics_identity(&src, &id);
    fss_bag_set_basics_time(&src, &t);
    fss_bag_set_basics_status(&src, FSS_BASICS_STATUS_OK);
    fss_bag_set_tlm_address(&src, &a);
    fss_bag_set_tlm_size(&src, &z);
    fss_bag_set_tlm_direction(&src, FSS_TLM_DIRECTION_WRITE);
    fss_bag_set_tlm_payload(&src, data, sizeof data);

    /* Repro of the connect-port-shaped issue: long qname + large bytes. */
    uint8_t big[417];
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i & 0xff);
    fss_bag_add(&src, "fss-community:orchestration/connect-port",
                "0.1.0", "raw", big, sizeof big);

    /* Encode */
    uint8_t buf[4096];
    size_t  enc_len = 0;
    int rc = fss_bag_encode_cbor(&src, buf, sizeof buf, &enc_len);
    assert(rc == 0);
    printf("encoded %zu bytes (%zu fields)\n", enc_len, fss_bag_count(&src));

    /* Decode */
    fss_bag_t dst = {0};
    rc = fss_bag_decode_cbor(buf, enc_len, &dst);
    assert(rc == 0);
    assert(fss_bag_count(&dst) == fss_bag_count(&src));
    printf("decoded %zu fields\n", fss_bag_count(&dst));

    /* Verify each typed field round-tripped. */
    fss_basics_identity_t   id2;
    fss_basics_time_t       t2;
    fss_basics_status_t     s2;
    fss_tlm_address_t       a2;
    fss_tlm_size_t          z2;
    fss_tlm_direction_t     d2;
    const uint8_t          *p2 = NULL; size_t pl2 = 0;

    assert(fss_bag_get_basics_identity(&dst, &id2));
    assert(strcmp(id2.name, "cpu0") == 0);
    assert(strcmp(id2.version, "0.1.0") == 0);

    assert(fss_bag_get_basics_time(&dst, &t2));
    assert(t2.seconds == 1.5);
    assert(t2.step == 42);

    assert(fss_bag_get_basics_status(&dst, &s2));
    assert(s2 == FSS_BASICS_STATUS_OK);

    assert(fss_bag_get_tlm_address(&dst, &a2));
    assert(strcmp(a2.space, "system") == 0);
    assert(a2.offset == 0xdeadbeefULL);

    assert(fss_bag_get_tlm_size(&dst, &z2));
    assert(z2.bytes == 16);

    assert(fss_bag_get_tlm_direction(&dst, &d2));
    assert(d2 == FSS_TLM_DIRECTION_WRITE);

    assert(fss_bag_get_tlm_payload(&dst, &p2, &pl2));
    assert(pl2 == 16);
    assert(memcmp(p2, data, 16) == 0);

    /* Verify the long qname + 417-byte bytes round-tripped. */
    const fss_bag_field_t *cp = fss_bag_lookup(&dst,
        "fss-community:orchestration/connect-port");
    assert(cp != NULL);
    assert(cp->bytes_len == 417);
    assert(memcmp(cp->bytes, big, 417) == 0);

    fss_bag_clear(&src);
    fss_bag_clear(&dst);

    printf("PASS — round-trip successful\n");
    return 0;
}
