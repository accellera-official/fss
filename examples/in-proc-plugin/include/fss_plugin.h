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

#include <fss/bag.h>     /* fss_bag_t et al — shared with all FSS bindings */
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
