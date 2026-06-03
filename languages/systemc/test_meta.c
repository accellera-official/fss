/*
 * test_meta.c — unit test for the carrier-agnostic meta resolver (fss/c/meta.h).
 *
 * Uses the build-time-generated FSS_TLM_META (the canonical CBOR meta of the
 * TLM carrier) as a real, non-trivial input and checks that resolving the
 * txn:: fields by qname yields the expected offsets from the composition
 * (known_carriers/tlm/transaction.jsonnet).
 *
 * Path B (resolve-from-meta) is the assertion; the expected offsets are
 * hard-coded locally to match the composition (no longer cross-checked against
 * a now-deleted hand-written header).
 */
#include "fss/c/meta.h"
#include "fss/known_carriers/tlm_id.h"   /* generated: FSS_TLM_ID / FSS_TLM_META */

#include <stdio.h>
#include <string.h>

/* Expected offsets from known_carriers/tlm/transaction.jsonnet. */
enum {
    EXP_LOCATOR   =  0,
    EXP_OPERATION =  8,
    EXP_LENGTH    = 12,
    EXP_DATA      = 16,
    EXP_STATUS    = 24,
    EXP_STREAMING = 28,
    EXP_BE        = 32,
    EXP_BE_LEN    = 40,
    EXP_DMI       = 44,
    EXP_GPOPT     = 48,
};

static int check(const char *qname, uint32_t want_off, int *fails) {
    uint32_t off = 0xffffffffu, size = 0;
    int ok = fss_meta_find(FSS_TLM_META, FSS_TLM_META_LEN, qname, &off, &size);
    if (!ok || off != want_off) {
        printf("  FAIL %-24s resolved=%d off=%u (want %u)\n", qname, ok, off, want_off);
        (*fails)++;
        return 0;
    }
    printf("  ok   %-24s off=%u size=%u\n", qname, off, size);
    return 1;
}

int main(void) {
    int fails = 0;

    printf("resolve txn:: fields from FSS_TLM_META by qname:\n");
    check("txn::Locator",          EXP_LOCATOR,   &fails);
    check("txn::Operation",        EXP_OPERATION, &fails);
    check("txn::Length",           EXP_LENGTH,    &fails);
    check("txn::Data",             EXP_DATA,      &fails);
    check("txn::Status",           EXP_STATUS,    &fails);
    check("txn::StreamingWidth",   EXP_STREAMING, &fails);
    check("txn::ByteEnable",       EXP_BE,        &fails);
    check("txn::ByteEnableLength", EXP_BE_LEN,    &fails);
    check("txn::DmiAllowed",       EXP_DMI,       &fails);
    check("tlm::GpOption",         EXP_GPOPT,     &fails);

    /* A sub-meta entry (core::Extensions) must NOT resolve as a data field. */
    uint32_t o, s;
    if (fss_meta_find(FSS_TLM_META, FSS_TLM_META_LEN, "core::Extensions", &o, &s)) {
        printf("  FAIL core::Extensions resolved as a data field (it is a sub-meta)\n");
        fails++;
    } else {
        printf("  ok   core::Extensions correctly not a data field\n");
    }

    /* An absent qname must fail. */
    if (fss_meta_find(FSS_TLM_META, FSS_TLM_META_LEN, "txn::Nonexistent", &o, &s)) {
        printf("  FAIL absent qname resolved\n");
        fails++;
    }

    /* Cache path agrees with direct find. */
    fss_meta_cache_t *cache = fss_meta_cache_create();
    uint32_t c1 = 0, c2 = 0, sz;
    fss_meta_resolve(cache, FSS_TLM_ID, FSS_TLM_META, FSS_TLM_META_LEN, "txn::Status", &c1, &sz);
    fss_meta_resolve(cache, FSS_TLM_ID, FSS_TLM_META, FSS_TLM_META_LEN, "txn::Status", &c2, &sz); /* cached */
    if (c1 != EXP_STATUS || c2 != EXP_STATUS) {
        printf("  FAIL cache resolve off=%u/%u (want %u)\n", c1, c2, EXP_STATUS);
        fails++;
    } else {
        printf("  ok   cache resolve txn::Status off=%u (both lookups)\n", c1);
    }
    fss_meta_cache_destroy(cache);

    if (fails == 0) {
        printf("[OK] c meta resolver: all txn:: fields resolved at expected offsets\n");
        return 0;
    }
    printf("[FAIL] c meta resolver: %d failures\n", fails);
    return 1;
}
