/*
 * controller.c — FSS CAN controller: a language-neutral can::frame relay.
 *
 * The bridge node of the CAN platform.  It demonstrates the two carrier-flow
 * shapes meeting at one node:
 *   - inbound  endpoint "tx"     — RECEIVES a can::frame ROUND-TRIP from the
 *                                  initiator (the synchronous send returns this
 *                                  node's status: the controller's ack).
 *   - outbound endpoint "can_tx" — SENDS the same can::frame ONE-WAY to the CAN
 *                                  device.  Bound downstream by the host.
 *
 * A frame arriving on "tx" is forwarded verbatim out "can_tx"; the controller
 * neither inspects nor mutates the carrier (classic CAN is fire-and-forget, so
 * there is no write-back to ferry).  It is plain C — no kernel, no language
 * runtime — so any transport can host it in any process via open().
 */
#include "fss/artefact_abi.h"
#include "fss/endpoint.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    fss_endpoint_t tx;       /* inbound: receive = forward (set below)        */
    fss_endpoint_t can_tx;   /* outbound: send/send_ctx installed by the host */
    unsigned       fwd_count;
} can_controller;

/* Inbound on "tx": forward the carrier one-way out "can_tx" and return the
 * downstream status as this node's round-trip ack to the initiator. */
static int tx_receive(void *self, fss_carrier_t *c)
{
    can_controller *n = (can_controller *)self;
    n->fwd_count++;
    if (n->can_tx.send)
        return n->can_tx.send(n->can_tx.send_ctx, c);
    return FSS_SEND_NO_RECEIVER;   /* downstream not bound yet */
}

FSS_EXPORT fss_node_t *fss_create(fss_transport_t *t, const char *name)
{
    (void)t; (void)name;
    can_controller *n = (can_controller *)calloc(1, sizeof(can_controller));
    if (!n) return NULL;
    n->tx.self     = n;
    n->tx.receive  = tx_receive;
    /* can_tx: an outbound endpoint — send/send_ctx are filled by the host's
     * bind(can_tx, "<device>/can_rx") over the downstream transport. */
    return (fss_node_t *)n;
}

FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name)
{
    can_controller *n = (can_controller *)node;
    if (strcmp(endpoint_name, "tx") == 0)     return &n->tx;
    if (strcmp(endpoint_name, "can_tx") == 0) return &n->can_tx;
    return NULL;
}

FSS_EXPORT void fss_destroy(fss_node_t *node)
{
    free(node);
}
