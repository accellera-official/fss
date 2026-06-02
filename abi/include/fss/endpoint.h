/*
 * fss/endpoint.h — one of the two main FSS objects.
 *
 *   endpoint    receive callback + private state + bound peer.
 *               Owned by an artefact (fss/artefact_abi.h); each
 *               artefact exposes one or more.  Wrapped per language.
 *   transport   the other main object (fss/transport_abi.h):
 *               communicates carriers (fss/carrier.h) between bound
 *               endpoints.
 *
 * fss_node_t is an opaque handle to an artefact instance; endpoints
 * are resolved on it by name.
 */
#ifndef FSS_ENDPOINT_H
#define FSS_ENDPOINT_H

#include "fss/carrier.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void fss_node_t;

typedef void (*fss_receive_fn)(void *self, fss_carrier_t *carrier);

typedef struct fss_endpoint fss_endpoint_t;
struct fss_endpoint {
    void           *self;        /* artefact-defined per-endpoint state */
    fss_receive_fn  receive;     /* receive(self, carrier) on delivery */
    fss_endpoint_t *peer;        /* bound peer; null when unbound */
};

#ifdef __cplusplus
}
#endif
#endif
