/*
 * fss/orchestration.h — struct definitions for FSS orchestration commands.
 *
 * These structs are the data regions of carrier payloads for
 * connect-port and peer-ref commands.  The layouts that describe them
 * are in fss/orch_layouts.h.
 */

#ifndef FSS_ORCHESTRATION_H
#define FSS_ORCHESTRATION_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FSS_ORCH_NAME_MAX      64
#define FSS_ORCH_TRANSPORT_MAX 32
#define FSS_ORCH_ENDPOINT_MAX  192

typedef struct fss_orch_peer_ref {
    char name      [FSS_ORCH_NAME_MAX];
    char transport [FSS_ORCH_TRANSPORT_MAX];
    char endpoint  [FSS_ORCH_ENDPOINT_MAX];
} fss_orch_peer_ref_t;

#define FSS_ORCH_PORT_MAX 64

typedef struct fss_orch_connect_port {
    char                local_port[FSS_ORCH_PORT_MAX];
    fss_orch_peer_ref_t peer;
    char                peer_port [FSS_ORCH_PORT_MAX];
    bool                bidirectional;
} fss_orch_connect_port_t;

#ifdef __cplusplus
}
#endif
#endif
