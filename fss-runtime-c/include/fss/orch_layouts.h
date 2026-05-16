/*
 * fss/orch_layouts.h — canonical carrier layouts for orchestration.
 *
 * Each "command" used in FSS orchestration (lifecycle, connect-port,
 * peer-ref, bootstrap, ack) is a carrier with a specific layout.
 * The layout's content-hash id is the command's identity — receivers
 * dispatch on it directly, no qname strings on the hot path.
 *
 * Two endpoints that build the same canonical layout produce the
 * same id without coordination; this is the carrier-mechanism
 * equivalent of the bag's qname-lookup-by-string.
 *
 * All layouts here are singletons built on first call.  Both ends of
 * any orchestration call build the same singleton independently and
 * compute matching ids.
 */

#ifndef FSS_ORCH_LAYOUTS_H
#define FSS_ORCH_LAYOUTS_H

#include "fss/carrier.h"
#include "fss/intern.h"
#include "fss/layout.h"
#include "fss/orchestration.h"

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Lifecycle commands --------------------------------------------
 *
 * Each lifecycle command has its own layout (empty data payload).
 * The layout's id IS the command identity.  No data is needed; just
 * detecting the right id at the receiver suffices.  Responses use
 * the orch_status layout (just a status code).
 */

#define FSS_LIFECYCLE_QNAME(name) "fss-community:lifecycle/" name

static inline const fss_layout_t *
fss_orch_layout_lifecycle(const char *qname)
{
    fss_layout_builder_t *b = fss_layout_builder_create();
    /* Layout has one field of 0 bytes whose qname IS the command. */
    fss_layout_builder_add(b, fss_intern(qname), "0.1.0", "raw", 0);
    return fss_layout_builder_build(b);
}

#define FSS_DEFINE_LIFECYCLE_LAYOUT(name, qname_str)                  \
    static inline const fss_layout_t *                                \
    fss_orch_layout_##name(void)                                      \
    {                                                                 \
        static const fss_layout_t *cached = NULL;                     \
        if (!cached) cached = fss_orch_layout_lifecycle(qname_str);   \
        return cached;                                                \
    }

FSS_DEFINE_LIFECYCLE_LAYOUT(initialise, FSS_LIFECYCLE_QNAME("initialise"))
FSS_DEFINE_LIFECYCLE_LAYOUT(start,      FSS_LIFECYCLE_QNAME("start"))
FSS_DEFINE_LIFECYCLE_LAYOUT(stop,       FSS_LIFECYCLE_QNAME("stop"))
FSS_DEFINE_LIFECYCLE_LAYOUT(finalise,   FSS_LIFECYCLE_QNAME("finalise"))

/* ---- Status response -----------------------------------------------
 *
 * A simple response carrier carrying just a u32 status code.  The
 * field is mutable so the receiver writes it. */

typedef struct fss_orch_status_payload {
    uint32_t status;
} fss_orch_status_payload_t;

static inline const fss_layout_t *
fss_orch_layout_status(void)
{
    static const fss_layout_t *cached = NULL;
    if (cached) return cached;
    fss_layout_builder_t *b = fss_layout_builder_create();
    fss_layout_builder_add_mutable(b,
        fss_intern("fss-community:basics/status"),
        "0.1.0", "u32", 4);
    cached = fss_layout_builder_build(b);
    return cached;
}

/* ---- Connect-port --------------------------------------------------
 *
 * Carries the same fields as fss_orch_connect_port_t, layout-described.
 * The data region IS the struct, byte-for-byte. */

static inline const fss_layout_t *
fss_orch_layout_connect_port(void)
{
    static const fss_layout_t *cached = NULL;
    if (cached) return cached;
    fss_layout_builder_t *b = fss_layout_builder_create();

    /* Layout matches fss_orch_connect_port_t in-memory. */
    fss_layout_builder_add(b,
        fss_intern("fss-community:orchestration/local-port"),
        "0.1.0", "utf8", FSS_ORCH_PORT_MAX);
    fss_layout_builder_add(b,
        fss_intern("fss-community:orchestration/peer/name"),
        "0.1.0", "utf8", FSS_ORCH_NAME_MAX);
    fss_layout_builder_add(b,
        fss_intern("fss-community:orchestration/peer/transport"),
        "0.1.0", "utf8", FSS_ORCH_TRANSPORT_MAX);
    fss_layout_builder_add(b,
        fss_intern("fss-community:orchestration/peer/endpoint"),
        "0.1.0", "utf8", FSS_ORCH_ENDPOINT_MAX);
    fss_layout_builder_add(b,
        fss_intern("fss-community:orchestration/peer-port"),
        "0.1.0", "utf8", FSS_ORCH_PORT_MAX);
    fss_layout_builder_add(b,
        fss_intern("fss-community:orchestration/bidirectional"),
        "0.1.0", "bool", 1);

    cached = fss_layout_builder_build(b);
    return cached;
}

#ifdef __cplusplus
}
#endif
#endif
