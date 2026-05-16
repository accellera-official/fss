/*
 * test_gen.c — round-trip a bag through ONLY the generated API.
 *
 * Confirms that fss-gen-typed-c produces working setters/getters for
 * fss-community:basics: time (record), status (enum), error (record
 * with cross-reference), time-window (record with cross-reference).
 */

#include "fss/basics_gen.h"
#include <fss/bag.h>
#include <fss/cbor.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
    fss_bag_t src = {0};

    /* time — leaf record */
    fss_community_basics_time_t t = { .seconds = 42.5, .step = 7 };
    fss_bag_set_time(&src, &t);

    /* status — enum */
    fss_bag_set_status(&src, FSS_COMMUNITY_BASICS_STATUS_TIMEOUT);

    /* time-window — record-of-records (cross-reference) */
    fss_community_basics_time_window_t tw = {
        .from = { .seconds = 0.0, .step = 0 },
        .to   = { .seconds = 1.0, .step = 100 },
    };
    fss_bag_set_time_window(&src, &tw);

    /* error — cross-reference to status enum */
    fss_community_basics_error_t err = {
        .status  = FSS_COMMUNITY_BASICS_STATUS_SLAVE_ERROR,
        .message = "out of range",
        .cause   = "test",
    };
    fss_bag_set_error(&src, &err);

    /* Round-trip via CBOR */
    uint8_t buf[2048];
    size_t  len;
    if (fss_bag_encode_cbor(&src, buf, sizeof buf, &len) != 0) {
        fprintf(stderr, "encode failed\n");
        return 1;
    }
    printf("encoded %zu bytes (%zu fields)\n", len, fss_bag_count(&src));

    fss_bag_t dst = {0};
    if (fss_bag_decode_cbor(buf, len, &dst) != 0) {
        fprintf(stderr, "decode failed\n");
        return 1;
    }
    printf("decoded %zu fields\n", fss_bag_count(&dst));

    /* Verify each round-tripped */
    fss_community_basics_time_t       t2;
    fss_community_basics_status_t     s2;
    fss_community_basics_time_window_t tw2;
    fss_community_basics_error_t      err2;

    assert(fss_bag_get_time(&dst, &t2));
    assert(t2.seconds == 42.5 && t2.step == 7);

    assert(fss_bag_get_status(&dst, &s2));
    assert(s2 == FSS_COMMUNITY_BASICS_STATUS_TIMEOUT);

    assert(fss_bag_get_time_window(&dst, &tw2));
    assert(tw2.from.step == 0 && tw2.to.step == 100);

    assert(fss_bag_get_error(&dst, &err2));
    assert(err2.status == FSS_COMMUNITY_BASICS_STATUS_SLAVE_ERROR);

    fss_bag_clear(&src);
    fss_bag_clear(&dst);

    printf("PASS — generated API round-trips correctly\n");
    return 0;
}
