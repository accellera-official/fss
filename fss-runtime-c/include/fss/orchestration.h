/*
 * fss/orchestration.h — typed accessors for fss-community:orchestration.
 */

#ifndef FSS_ORCHESTRATION_H
#define FSS_ORCHESTRATION_H

#include "fss/bag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* qname: "fss-community:orchestration/peer-ref"
 *
 * Strings are inline so the struct round-trips cleanly through any
 * encoding (raw bytes for in-proc, CBOR for cross-process).  Sizes
 * are generous but bounded; if a deployment outgrows them, use a
 * proper CBOR-encoded variant. */
#define FSS_ORCH_NAME_MAX      64
#define FSS_ORCH_TRANSPORT_MAX 32
#define FSS_ORCH_ENDPOINT_MAX  192

typedef struct fss_orch_peer_ref {
    char name      [FSS_ORCH_NAME_MAX];
    char transport [FSS_ORCH_TRANSPORT_MAX];
    char endpoint  [FSS_ORCH_ENDPOINT_MAX];
} fss_orch_peer_ref_t;

/* qname: "fss-community:orchestration/parent" */
int  fss_bag_set_orch_parent(fss_bag_t *b, const fss_orch_peer_ref_t *v);
bool fss_bag_get_orch_parent(const fss_bag_t *b, fss_orch_peer_ref_t *out);

/* qname: "fss-community:orchestration/config-source" */
int  fss_bag_set_orch_config_source(fss_bag_t *b, const fss_orch_peer_ref_t *v);
bool fss_bag_get_orch_config_source(const fss_bag_t *b, fss_orch_peer_ref_t *out);

/* qname: "fss-community:orchestration/connect-port" */
#define FSS_ORCH_PORT_MAX 64

typedef struct fss_orch_connect_port {
    char                local_port[FSS_ORCH_PORT_MAX];
    fss_orch_peer_ref_t peer;
    char                peer_port [FSS_ORCH_PORT_MAX];
    bool                bidirectional;
} fss_orch_connect_port_t;

int  fss_bag_set_orch_connect_port(fss_bag_t *b, const fss_orch_connect_port_t *v);
bool fss_bag_get_orch_connect_port(const fss_bag_t *b, fss_orch_connect_port_t *out);

#ifdef __cplusplus
}
#endif
#endif
