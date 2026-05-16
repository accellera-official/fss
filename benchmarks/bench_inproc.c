/*
 * bench_inproc.c — TLM via the in-proc-plugin transport.
 *
 * Three variants, in ascending order of performance:
 *
 *   A. Heap bag per call — fss_bag_t {0} + fss_bag_clear() every iteration.
 *      Allocator dominates.
 *
 *   B. Pre-filled bag — bag built once at startup with all qname/version/
 *      encoding strings in place.  On each call only the address offset and
 *      payload byte are updated in-place via fss_bag_update_bytes().
 *      No arena rewind, no string copies, no allocator on the hot path.
 *
 *   C. Capability-negotiated fast path — one probe at startup; peer returns
 *      a flat-struct handler fnptr.  b_transport reduces to one indirect
 *      call into a POD fss_fastpath_tlm_txn_t.  No bag at all on hot path.
 */

#include "bench_common.h"
#include "../examples/in-proc-plugin/include/fss_plugin.h"

#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/fast-path-tlm.h>
#include <fss/intern.h>
#include <fss/layout.h>
#include <fss/tlm-fields.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <mem_plugin.dylib>\n", argv[0]);
        return 2;
    }

    void *dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "%s\n", dlerror()); return 1; }

    fss_plugin_node_t *(*create)(const char *, const fss_bag_t *) =
        dlsym(dl, "fss_plugin_create");
    fss_plugin_stream_handler_t (*handler_fn)(fss_plugin_node_t *) =
        dlsym(dl, "fss_plugin_handler");
    void (*destroy)(fss_plugin_node_t *) = dlsym(dl, "fss_plugin_destroy");
    if (!create || !handler_fn || !destroy) return 1;

    fss_plugin_carrier_handler_t (*carrier_handler_fn)(fss_plugin_node_t *) =
        dlsym(dl, "fss_plugin_carrier_handler");

    fss_bag_t bootstrap = {0};
    fss_plugin_node_t *node = create("mem_bench", &bootstrap);
    fss_plugin_stream_handler_t handler = handler_fn(node);
    fss_plugin_carrier_handler_t carrier_handler =
        carrier_handler_fn ? carrier_handler_fn(node) : NULL;
    fss_bag_clear(&bootstrap);

    const uint64_t N = 1 * 1000 * 1000;
    uint8_t data[1] = { 0xa5 };

    /* ---------- Variant A: heap bag per call ----------------------------- */
    {
        for (uint64_t i = 0; i < 1000; i++) {
            fss_bag_t req = {0}, resp = {0};
            fss_tlm_address_t a = { .space = "system", .offset = i & 0x3fff };
            fss_tlm_size_t    z = { .bytes = 1 };
            fss_bag_set_tlm_address  (&req, &a);
            fss_bag_set_tlm_size     (&req, &z);
            fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
            fss_bag_set_tlm_payload  (&req, data, 1);
            handler(node, "tlm-in", &req, &resp);
            fss_bag_clear(&req); fss_bag_clear(&resp);
        }
        uint64_t start = now_ns();
        for (uint64_t i = 0; i < N; i++) {
            fss_bag_t req = {0}, resp = {0};
            fss_tlm_address_t a = { .space = "system", .offset = i & 0x3fff };
            fss_tlm_size_t    z = { .bytes = 1 };
            fss_bag_set_tlm_address  (&req, &a);
            fss_bag_set_tlm_size     (&req, &z);
            fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
            fss_bag_set_tlm_payload  (&req, data, 1);
            handler(node, "tlm-in", &req, &resp);
            fss_bag_clear(&req); fss_bag_clear(&resp);
        }
        report("in-proc (heap, clear/call)", N, now_ns() - start);
    }

    /* ---------- Variant B: pre-filled bag, update bytes in-place --------- *
     *
     * Build req and resp once.  The four fields (address, size, direction,
     * payload) are written into the arena with their full qname/version/
     * encoding metadata.  On each hot-path call we only overwrite the two
     * fields that change: the address offset (8 bytes) and the payload byte
     * (1 byte).  Everything else — qname strings, version, encoding, size,
     * direction — stays untouched in the arena.
     *
     * fss_bag_update_bytes() writes directly into the arena at the existing
     * field slot; no arena rewind, no string copies, no allocator.
     */
    {
        /* Build once. Use add_copy so all strings are owned by the arena. */
        FSS_BAG_STACK_DEFINE(req,  8, 512);
        FSS_BAG_STACK_DEFINE(resp, 8, 256);

        fss_tlm_address_t a0 = { .space = "system", .offset = 0 };
        fss_tlm_size_t    z0 = { .bytes = 1 };
        fss_bag_set_tlm_address  (&req, &a0);
        fss_bag_set_tlm_size     (&req, &z0);
        fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
        fss_bag_set_tlm_payload  (&req, data, 1);

        /* Locate the field indices for address and payload. */
        size_t addr_idx    = (size_t)-1;
        size_t payload_idx = (size_t)-1;
        for (size_t fi = 0; fi < fss_bag_count(&req); fi++) {
            const fss_bag_field_t *f = fss_bag_field(&req, fi);
            if (strcmp(f->qname, "fss-community:tlm-fields/address") == 0)
                addr_idx = fi;
            if (strcmp(f->qname, "fss-community:tlm-fields/payload") == 0)
                payload_idx = fi;
        }

        /* Warm. */
        for (uint64_t i = 0; i < 1000; i++) {
            fss_tlm_address_t a = { .space = "system", .offset = i & 0x3fff };
            fss_bag_update_bytes(&req, addr_idx,    &a,   sizeof a);
            fss_bag_update_bytes(&req, payload_idx, data, 1);
            fss_bag_reset(&resp);
            handler(node, "tlm-in", &req, &resp);
        }

        uint64_t start = now_ns();
        for (uint64_t i = 0; i < N; i++) {
            fss_tlm_address_t a = { .space = "system", .offset = i & 0x3fff };
            fss_bag_update_bytes(&req, addr_idx,    &a,   sizeof a);
            fss_bag_update_bytes(&req, payload_idx, data, 1);
            fss_bag_reset(&resp);
            handler(node, "tlm-in", &req, &resp);
        }
        report("in-proc (pre-filled, update)", N, now_ns() - start);
        fss_bag_clear(&req); fss_bag_clear(&resp);
    }

    /* ---------- Variant D: carrier with shared canonical layout ---------- *
     *
     * Both ends build the same fss_layout_t (5 fields, fixed offsets).
     * Both ends compute the same layout_id from the layout's content.
     * On each call, the initiator updates only the address and payload
     * bytes in the carrier's payload struct.  The receiver checks
     * layout_id against its known layout and, on match, casts the
     * payload to bench_tlm_payload_t * for native struct access.
     *
     * No bag, no string lookup, no allocation on the hot path.  The
     * payload IS the transaction struct. */
    if (carrier_handler) {
        const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

        fss_carrier_t req, resp;
        fss_carrier_alloc(&req,  layout);
        fss_carrier_alloc(&resp, layout);

        bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
        p->size      = 1;
        p->direction = BENCH_TLM_DIR_WRITE;
        p->data[0]   = data[0];

        for (uint64_t i = 0; i < 1000; i++) {
            p->address = i & 0x3fff;
            carrier_handler(node, "tlm-in", &req, &resp);
        }
        uint64_t start = now_ns();
        for (uint64_t i = 0; i < N; i++) {
            p->address = i & 0x3fff;
            carrier_handler(node, "tlm-in", &req, &resp);
        }
        report("in-proc (carrier, layout match)", N, now_ns() - start);

        fss_carrier_free(&req);
        fss_carrier_free(&resp);
    }

    /* ---------- Variant C: capability-negotiated fast path --------------- */
    {
        FSS_BAG_STACK_DEFINE(probe, 4, 64);
        FSS_BAG_STACK_DEFINE(reply, 4, 64);
        fss_bag_add(&probe, FSS_FASTPATH_TLM_PROBE_QNAME,
                    FSS_FASTPATH_TLM_VERSION, "raw", NULL, 0);
        handler(node, "tlm-in", &probe, &reply);

        fss_fastpath_tlm_handle_t h;
        if (fss_bag_get_fastpath_tlm_handle(&reply, &h)) {
            fss_fastpath_tlm_handler_t fast =
                (fss_fastpath_tlm_handler_t)h.handler;
            void *fast_ctx = (void *)h.ctx;

            for (uint64_t i = 0; i < 1000; i++) {
                fss_fastpath_tlm_txn_t t = {
                    .address = i & 0x3fff, .size = 1,
                    .direction = FSS_FASTPATH_TLM_WRITE,
                    .data = data, .status = 0,
                };
                fast(fast_ctx, &t);
            }
            uint64_t start = now_ns();
            for (uint64_t i = 0; i < N; i++) {
                fss_fastpath_tlm_txn_t t = {
                    .address = i & 0x3fff, .size = 1,
                    .direction = FSS_FASTPATH_TLM_WRITE,
                    .data = data, .status = 0,
                };
                fast(fast_ctx, &t);
            }
            report("in-proc (fast path direct)", N, now_ns() - start);
        }
        fss_bag_clear(&probe); fss_bag_clear(&reply);
    }

    destroy(node);
    dlclose(dl);
    return 0;
}
