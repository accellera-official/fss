/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * test_meta.c — unit test for the carrier-agnostic meta resolver (fss/c/meta.h).
 *
 * Uses the build-time-generated FSS_TLM_META (the canonical CBOR meta of the
 * TLM carrier) as a real, non-trivial input and checks that resolving the
 * bus:: fields by qname yields the expected offsets from the composition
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

/* Expected offsets from known_carriers/tlm/transaction.jsonnet — the COMPLETE
 * (live) carrier: real tlm_generic_payload offsets, core::TypeId (vptr) at 0. */
enum {
    EXP_TYPEID    =  0,
    EXP_LOCATOR   =  8,
    EXP_OPERATION = 16,
    EXP_DATA      = 24,
    EXP_LENGTH    = 32,
    EXP_STATUS    = 36,
    EXP_DMI       = 40,
    EXP_BE        = 48,
    EXP_BE_LEN    = 56,
    EXP_STREAMING = 60,
    EXP_GPOPT     = 64,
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

    printf("resolve bus:: fields from FSS_TLM_META by qname:\n");
    check("bus::Locator",          EXP_LOCATOR,   &fails);
    check("bus::Operation",        EXP_OPERATION, &fails);
    check("bus::Length",           EXP_LENGTH,    &fails);
    check("bus::Data",             EXP_DATA,      &fails);
    check("bus::Status",           EXP_STATUS,    &fails);
    check("bus::StreamingWidth",   EXP_STREAMING, &fails);
    check("bus::ByteEnable",       EXP_BE,        &fails);
    check("bus::ByteEnableLength", EXP_BE_LEN,    &fails);
    check("bus::DmiAllowed",       EXP_DMI,       &fails);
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
    if (fss_meta_find(FSS_TLM_META, FSS_TLM_META_LEN, "bus::Nonexistent", &o, &s)) {
        printf("  FAIL absent qname resolved\n");
        fails++;
    }

    /* Cache path agrees with direct find. */
    fss_meta_cache_t *cache = fss_meta_cache_create();
    uint32_t c1 = 0, c2 = 0, sz;
    fss_meta_resolve(cache, FSS_TLM_ID, FSS_TLM_META, FSS_TLM_META_LEN, "bus::Status", &c1, &sz);
    fss_meta_resolve(cache, FSS_TLM_ID, FSS_TLM_META, FSS_TLM_META_LEN, "bus::Status", &c2, &sz); /* cached */
    if (c1 != EXP_STATUS || c2 != EXP_STATUS) {
        printf("  FAIL cache resolve off=%u/%u (want %u)\n", c1, c2, EXP_STATUS);
        fails++;
    } else {
        printf("  ok   cache resolve bus::Status off=%u (both lookups)\n", c1);
    }
    fss_meta_cache_destroy(cache);

    /* Field iteration surfaces layout + length_at (what a wire serializer needs).
     * bus::Data must report layout fss:local-ptr with length_at bus::Length. */
    int nf = fss_meta_field_count(FSS_TLM_META, FSS_TLM_META_LEN);
    if (nf <= 0) {
        printf("  FAIL fss_meta_field_count returned %d\n", nf);
        fails++;
    } else {
        int saw_data_ptr = 0, saw_be_ptr = 0, saw_submeta = 0;
        for (int i = 0; i < nf; ++i) {
            fss_meta_field_t f;
            if (!fss_meta_field_at(FSS_TLM_META, FSS_TLM_META_LEN, i, &f)) {
                printf("  FAIL fss_meta_field_at(%d)\n", i); fails++; continue;
            }
            if (strcmp(f.qname, "bus::Data") == 0) {
                saw_data_ptr = (strcmp(f.layout, "fss:local-ptr") == 0 &&
                                strcmp(f.length_at, "bus::Length") == 0 &&
                                f.byte_offset == EXP_DATA);
            } else if (strcmp(f.qname, "bus::ByteEnable") == 0) {
                saw_be_ptr = (strcmp(f.layout, "fss:local-ptr") == 0 &&
                              strcmp(f.length_at, "bus::ByteEnableLength") == 0);
            } else if (strcmp(f.qname, "core::Extensions") == 0) {
                saw_submeta = f.is_submeta;
            }
        }
        if (!saw_data_ptr)  { printf("  FAIL bus::Data not reported as local-ptr@%d len@bus::Length\n", EXP_DATA); fails++; }
        else                  printf("  ok   bus::Data local-ptr, length_at=bus::Length\n");
        if (!saw_be_ptr)    { printf("  FAIL bus::ByteEnable not reported as local-ptr len@bus::ByteEnableLength\n"); fails++; }
        else                  printf("  ok   bus::ByteEnable local-ptr, length_at=bus::ByteEnableLength\n");
        if (!saw_submeta)   { printf("  FAIL core::Extensions not reported as sub-meta\n"); fails++; }
        else                  printf("  ok   core::Extensions reported as sub-meta\n");
    }

    if (fails == 0) {
        printf("[OK] c meta resolver: all bus:: fields resolved at expected offsets\n");
        return 0;
    }
    printf("[FAIL] c meta resolver: %d failures\n", fails);
    return 1;
}
