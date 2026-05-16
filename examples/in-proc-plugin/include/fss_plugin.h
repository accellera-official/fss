/*
 * FSS in-process plugin transport — C ABI
 *
 * This is a transport binding's C ABI, NOT the FSS standard.
 * It is what the qbox-equivalent of FSS looks like.
 *
 * The whole binding is three entry points + one signature.  All
 * orchestration (bootstrapping the plugin, fetching its manifest,
 * driving lifecycle, wiring ports) happens by exchanging FSS bags
 * over the stream-handler — no typed bind methods.
 *
 * Performance-shaped to match qbox's `fssBusIf::transmit` cost:
 * one function-pointer dispatch per bag, plus a handful of cycles
 * for stack-allocated wrappers.
 */

#ifndef FSS_PLUGIN_H
#define FSS_PLUGIN_H

#include <fss/bag.h>     /* fss_bag_t et al — legacy bag mechanism */
#include <fss/carrier.h> /* fss_carrier_t — the new layout-described shape */
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */

typedef struct fss_plugin_node fss_plugin_node_t;

/*
 * Stream handler — one signature serves every bag-stream the plugin
 * exposes.  The `stream_name` selects which stream this call targets.
 * Replies (when meaningful) are written into `response`; if the call
 * is one-way, `response` may be NULL.
 *
 * Returns 0 on success, non-zero on error.
 */
typedef int (*fss_plugin_stream_handler_t)(
    fss_plugin_node_t *self,
    const char        *stream_name,
    const fss_bag_t   *request,
    fss_bag_t         *response       /* may be NULL for one-way */
);

/* ------------------------------------------------------------------------- */

/*
 * For the in-proc transport, an "endpoint" is a (node, handler) pair.
 * `peer.endpoint` in orchestration peer-refs points to one of these.
 */
typedef struct fss_inproc_endpoint {
    fss_plugin_node_t          *node;
    fss_plugin_stream_handler_t handler;
} fss_inproc_endpoint_t;

/* ------------------------------------------------------------------------- */

/*
 * Plugin entry: create a new node instance.
 *
 * `bootstrap` carries the parent / config-source peer-refs (and
 * optionally an initial config sub-bag) — the plugin uses those to
 * find its way back to the orchestrator for everything else.
 *
 * Returns NULL on failure.
 */
fss_plugin_node_t *fss_plugin_create(
    const char      *name,
    const fss_bag_t *bootstrap
);

/*
 * Read the plugin's manifest.  Lifetime: valid until destroy().
 */
const fss_bag_t *fss_plugin_manifest(fss_plugin_node_t *node);

/*
 * Get the stream handler the plugin uses for inbound bags.  The
 * orchestrator calls this during wire-up; once it has the handler
 * and the stream names from the manifest, dispatching a bag is just
 * a function call.
 */
fss_plugin_stream_handler_t fss_plugin_handler(fss_plugin_node_t *node);

/* ------------------------------------------------------------------------- */
/* Carrier handler — the new path.                                           */
/* ------------------------------------------------------------------------- */

/*
 * Carrier handler — same role as the bag-stream handler but takes a
 * layout-described carrier.  Receivers branch on req->layout_id:
 *   - if it matches a layout the receiver knows, direct field access
 *     by offset (O(1) per field, no string lookups);
 *   - otherwise the receiver walks req->layout to find what it can.
 */
typedef int (*fss_plugin_carrier_handler_t)(
    fss_plugin_node_t   *self,
    const char          *stream_name,
    const fss_carrier_t *request,
    fss_carrier_t       *response
);

fss_plugin_carrier_handler_t fss_plugin_carrier_handler(fss_plugin_node_t *node);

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
 *
 * Receivers that match this layout_id can just cast payload to a
 * `bench_tlm_payload_t *` and do native struct access.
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

/* Slot indices.  The layout is built in this fixed order, so these
 * are compile-time constants (no lookup needed on the hot path). */
#define BENCH_TLM_SLOT_ADDRESS    0
#define BENCH_TLM_SLOT_SIZE       1
#define BENCH_TLM_SLOT_DIRECTION  2
#define BENCH_TLM_SLOT_DATA       3
#define BENCH_TLM_SLOT_STATUS     4

/* Build the canonical bench-tlm layout.  Same on every translation
 * unit; the layout_id is content-addressable, so two TUs (e.g. the
 * benchmark and the loaded plugin) produce the same id and can dispatch
 * on it. */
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

/*
 * Tear down.
 */
void fss_plugin_destroy(fss_plugin_node_t *node);

/* ------------------------------------------------------------------------- */
/*
 * That is the entire C ABI.  Every FSS in-process plugin exports
 * exactly these four symbols.  The rest is the bag mechanism + the
 * orchestration vocabulary, both of which are language-neutral.
 */
/* ------------------------------------------------------------------------- */

#ifdef __cplusplus
}
#endif
#endif
