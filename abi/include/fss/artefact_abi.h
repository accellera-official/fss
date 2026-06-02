/*
 * fss/artefact_abi.h — C entry points an FSS-deployable artefact
 * (.dylib/.so/.dll, any source language) exports for binary-loader
 * transports.
 *
 * Normative for the binary-loader (dlopen) transport family: any
 * artefact loaded via dlopen + symbol lookup MUST export these entry
 * points (in-proc today; future FMI/WASM/SO-based loaders).  Out-of-
 * process transports (e.g. zenoh) don't use this — the artefact runs
 * as its own process and the transport just shuttles carriers.
 *
 * An artefact owns its endpoints (fss/endpoint.h); a host loads it
 * and uses a transport (fss/transport_abi.h) to communicate carriers
 * between those endpoints.
 *
 *   fss_create       — instantiate the artefact; transport + name.
 *   fss_destroy      — tear down the artefact.
 *   fss_get_endpoint — resolve a named endpoint on the artefact;
 *                      handle is valid until fss_destroy(node).
 *
 * Lifecycle (start/stop) is NOT an ABI verb — it is a sim::event
 * carrier sent to the artefact's fss/sim standard port (a binding-
 * provided endpoint returned by fss_get_endpoint(node, "fss/sim")).
 *
 * One artefact type per .dylib for now (singleton symbols).  A future
 * spec revision may add an optional `fss_artefact_manifest` entry
 * point for multi-type libraries; loaders should prefer it when
 * exported and fall back to `fss_create` otherwise.
 */
#ifndef FSS_ARTEFACT_ABI_H
#define FSS_ARTEFACT_ABI_H

#include "fss/transport_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  define FSS_EXPORT __declspec(dllexport)
#else
#  define FSS_EXPORT __attribute__((visibility("default")))
#endif

FSS_EXPORT fss_node_t     *fss_create      (fss_transport_t *transport,
                                            const char *name);
FSS_EXPORT void            fss_destroy     (fss_node_t *handle);
FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node,
                                            const char *endpoint_name);

#ifdef __cplusplus
}
#endif
#endif
