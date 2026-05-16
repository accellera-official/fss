/*
 * FSS in-process plugin transport — C ABI
 *
 * The whole binding is two entry points + one signature.  All
 * orchestration (lifecycle, wiring ports) happens by exchanging FSS
 * carriers over the carrier-handler — no typed bind methods, no bags.
 */

#ifndef FSS_PLUGIN_H
#define FSS_PLUGIN_H

#include <fss/carrier.h>
#include <fss/intern.h>
#include <fss/layout.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */

typedef struct fss_plugin_node fss_plugin_node_t;

/*
 * Carrier handler — one signature serves every carrier-stream the plugin
 * exposes.  The `stream_name` selects which stream this call targets.
 * Replies are written into `response`.
 *
 * Returns 0 on success, non-zero on error.
 */
typedef int (*fss_plugin_carrier_handler_t)(
    fss_plugin_node_t   *self,
    const char          *stream_name,
    const fss_carrier_t *request,
    fss_carrier_t       *response
);

/* ------------------------------------------------------------------------- */

/*
 * For the in-proc transport, an "endpoint" is a (node, handler) pair.
 * `peer.endpoint` in orchestration peer-refs points to one of these.
 */
typedef struct fss_inproc_endpoint {
    fss_plugin_node_t            *node;
    fss_plugin_carrier_handler_t  carrier_handler;
} fss_inproc_endpoint_t;

/* ------------------------------------------------------------------------- */

/*
 * Plugin entry: create a new node instance.
 *
 * `name` is the node's logical name within the federation.
 * Returns NULL on failure.
 */
fss_plugin_node_t *fss_plugin_create(const char *name);

/*
 * Get the carrier handler the plugin uses for inbound carriers.
 */
fss_plugin_carrier_handler_t fss_plugin_carrier_handler(fss_plugin_node_t *node);

/*
 * Tear down.
 */
void fss_plugin_destroy(fss_plugin_node_t *node);

/* ------------------------------------------------------------------------- */
/* Canonical bench-tlm layout                                                */
/* ------------------------------------------------------------------------- */

/*
 * Used by the in-proc benchmark and mem_plugin.  Both ends call this
 * to obtain a singleton fss_layout_t with a stable layout_id.  The
 * payload struct it describes is:
 *
 *   uint64_t address;     // offset 0
 *   uint32_t size;        // offset 8
 *   uint32_t direction;   // offset 12  (0 = read, 1 = write)
 *   uint8_t  data[8];     // offset 16
 *   uint32_t status;      // offset 24
 *                         // total: 28 bytes
 */
typedef struct bench_tlm_payload {
    uint64_t address;
    uint32_t size;
    uint32_t direction;
    uint8_t  data[8];
    uint32_t status;
} bench_tlm_payload_t;

#define BENCH_TLM_DIR_READ   0u
#define BENCH_TLM_DIR_WRITE  1u

#define BENCH_TLM_SLOT_ADDRESS    0
#define BENCH_TLM_SLOT_SIZE       1
#define BENCH_TLM_SLOT_DIRECTION  2
#define BENCH_TLM_SLOT_DATA       3
#define BENCH_TLM_SLOT_STATUS     4

static inline const fss_layout_t *
fss_plugin_bench_tlm_layout(void)
{
    static const fss_layout_t *cached = NULL;
    if (cached) return cached;

    fss_layout_builder_t *b = fss_layout_builder_create();
    fss_layout_builder_add(b, fss_intern("fss-community:tlm-fields/address"),
                           "0.1.0", "raw", 8);
    fss_layout_builder_add(b, fss_intern("fss-community:tlm-fields/size"),
                           "0.1.0", "raw", 4);
    fss_layout_builder_add(b, fss_intern("fss-community:tlm-fields/direction"),
                           "0.1.0", "raw", 4);
    fss_layout_builder_add(b, fss_intern("fss-community:tlm-fields/payload"),
                           "0.1.0", "raw", 8);
    fss_layout_builder_add(b, fss_intern("fss-community:basics/status"),
                           "0.1.0", "raw", 4);
    cached = fss_layout_builder_build(b);
    return cached;
}

/* ------------------------------------------------------------------------- */

#ifdef __cplusplus
}
#endif
#endif
