/*
 * bench_inproc.c — TLM via the in-proc-plugin transport.
 *
 * Carrier variant: both ends build the same fss_layout_t (5 fields,
 * fixed offsets).  On each call, the initiator updates only the address
 * byte in the carrier's payload struct.  The receiver checks layout_id
 * against its known layout and, on match, casts the payload to
 * bench_tlm_payload_t * for native struct access.
 *
 * No bag, no string lookup, no allocation on the hot path.
 */

#include "bench_common.h"
#include "../examples/in-proc-plugin/include/fss_plugin.h"

#include <fss/carrier.h>
#include <fss/layout.h>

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

    fss_plugin_node_t *(*create)(const char *) =
        dlsym(dl, "fss_plugin_create");
    fss_plugin_carrier_handler_t (*carrier_handler_fn)(fss_plugin_node_t *) =
        dlsym(dl, "fss_plugin_carrier_handler");
    void (*destroy)(fss_plugin_node_t *) = dlsym(dl, "fss_plugin_destroy");
    if (!create || !carrier_handler_fn || !destroy) return 1;

    fss_plugin_node_t *node = create("mem_bench");
    fss_plugin_carrier_handler_t carrier_handler = carrier_handler_fn(node);

    const uint64_t N = 1 * 1000 * 1000;
    uint8_t data[1] = { 0xa5 };

    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_WRITE;
    p->data[0]   = data[0];

    /* Warm */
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
    destroy(node);
    dlclose(dl);
    return 0;
}
