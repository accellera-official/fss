/*
 * fss/transport_abi.h — vtable for the FSS transport object.
 *
 *   transport   one of the two main FSS objects (the other is the
 *               endpoint, fss/endpoint.h).  Communicates carriers
 *               (fss/carrier.h) between endpoints.  A program
 *               uses >= 1 transport.  Wrapped per implementation
 *               (in-proc, zenoh, FMI binary, ...).
 *
 * Normative for the binary-loader (dlopen) transport family: artefacts
 * and transports built independently and loaded into one process MUST agree
 * on this ABI (struct layouts + symbol names) to interoperate.  The carrier
 * byte format (carrier.h) is normative universally — peers that share no C
 * ABI (e.g. across a wire transport) still agree on it.  A different
 * transport family may define its own in-process rendezvous, but
 * interoperates with this one only through the carrier.
 *
 * Transport ABI = open / close / get_endpoint / send.
 * Bind and lifecycle are carriers, not verbs:
 *   - bind  → an fss::bind carrier sent to a peer locator via send().
 *   - start → a sim::event{Started} carrier to the fss/sim port via send().
 *
 * `send(dest, carrier)` is locator-addressed: `dest` names the
 * destination endpoint; the transport resolves it from its registry
 * (populated by get_endpoint calls) and delivers the carrier.
 */
#ifndef FSS_TRANSPORT_ABI_H
#define FSS_TRANSPORT_ABI_H

#include "fss/carrier.h"
#include "fss/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

/* send() return codes.  POSIX-shaped (0 = OK, non-zero = reason).
 * Carriers are atomic messages — byte-count semantics don't apply, so
 * this is the mq_send(3) shape, not the send(2) one. */
enum {
    FSS_SEND_OK          = 0,
    FSS_SEND_NO_DEST     = 1,   /* no endpoint registered for dest */
    FSS_SEND_NO_RECEIVER = 2,   /* registered endpoint has null receive */
    /* future: FSS_SEND_QUEUE_FULL, FSS_SEND_DISCONNECTED, ... */
};

typedef struct fss_transport fss_transport_t;
struct fss_transport {
    void *self;
    /* `name` is a string identifying what to open.  The format is
     * transport-defined for now; the FSS spec will eventually fix it
     * (likely a hierarchical path or URI-shaped). */
    fss_node_t     *(*open)        (void *self, const char *name);
    void            (*close)       (void *self, fss_node_t *node);
    fss_endpoint_t *(*get_endpoint)(void *self, fss_node_t *node,
                                    const char *endpoint_name);
    int             (*send)        (void *self, const char *dest,
                                    fss_carrier_t *carrier);
};

#ifdef __cplusplus
}
#endif
#endif
