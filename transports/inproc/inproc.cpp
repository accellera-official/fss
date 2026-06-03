/*
 * inproc.cpp — in-process FSS transport: dlopen + dlsym + dispatch.
 * One implementation of fss_transport_t (fss/transport_abi.h);
 * resolves an artefact's fss_create / fss_destroy / fss_get_endpoint
 * (fss/artefact_abi.h) and routes carriers in-process by direct callback.
 * bind() resolves a peer locator ONCE (via the artefact's get_endpoint) and
 * installs the outbound channel on the endpoint as the identity
 * local->send = peer->receive (no shim, no per-send lookup); thereafter the
 * model delivers with local->send(local->send_ctx, c).  send_to() is a
 * one-shot resolve + deliver that leaves the endpoint's bind untouched.
 */
#include "inproc.h"

#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>

namespace {

typedef fss_node_t *(*fss_create_fn)       (fss_transport_t *, const char *);
typedef void        (*fss_destroy_fn)      (fss_node_t *);
typedef fss_endpoint_t *(*fss_get_endpoint_fn) (fss_node_t *, const char *);

struct inproc_state {
    void                *dl              = nullptr;
    fss_create_fn        create_fn       = nullptr;
    fss_destroy_fn       destroy_fn      = nullptr;
    fss_get_endpoint_fn  get_endpoint_fn = nullptr;
    fss_node_t          *node            = nullptr;  /* last opened node */
    fss_transport_t      transport{};
};

fss_node_t *inproc_open(void *self, const char *name)
{
    auto *s = static_cast<inproc_state *>(self);
    fss_node_t *node = s->create_fn(&s->transport, name);
    if (node) s->node = node;
    return node;
}

void inproc_close(void *self, fss_node_t *node)
{
    auto *s = static_cast<inproc_state *>(self);
    s->destroy_fn(node);
}

fss_endpoint_t *inproc_get_endpoint(void *self, fss_node_t *node, const char *endpoint_name)
{
    auto *s = static_cast<inproc_state *>(self);
    return s->get_endpoint_fn(node, endpoint_name);
}

int inproc_bind(void *self, fss_endpoint_t *local, const char *peer_locator)
{
    auto *s = static_cast<inproc_state *>(self);
    if (!local || !s->node) {
        std::fprintf(stderr, "fss_inproc: bind: no local endpoint or no open node\n");
        return FSS_SEND_UNBOUND;
    }
    fss_endpoint_t *peer = s->get_endpoint_fn(s->node, peer_locator);
    if (!peer) {
        std::fprintf(stderr,
                     "fss_inproc: bind: peer locator '%s' did not resolve\n",
                     peer_locator ? peer_locator : "(null)");
        return FSS_SEND_UNBOUND;
    }
    /* In-proc: the outbound channel IS the peer's inbound delivery — install
     * it directly.  local->send(local->send_ctx, c) then calls
     * peer->receive(peer->self, c) with no transport on the path. */
    local->send     = peer->receive;
    local->send_ctx = peer->self;
    return FSS_SEND_OK;
}

int inproc_send_to(void *self, const char *peer_locator, fss_carrier_t *carrier)
{
    auto *s = static_cast<inproc_state *>(self);
    if (!s->node) return FSS_SEND_UNBOUND;
    fss_endpoint_t *peer = s->get_endpoint_fn(s->node, peer_locator);
    if (!peer)           return FSS_SEND_UNBOUND;
    if (!peer->receive)  return FSS_SEND_NO_RECEIVER;
    return peer->receive(peer->self, carrier);
}

} // namespace

extern "C" fss_transport_t *
fss_inproc_transport_create(const char *dll_path)
{
    auto *s = new inproc_state;

    s->dl = dlopen(dll_path, RTLD_NOW | RTLD_LOCAL);
    if (!s->dl) {
        std::fprintf(stderr, "fss_inproc_transport_create: dlopen %s: %s\n",
                     dll_path, dlerror());
        delete s;
        return nullptr;
    }

    s->create_fn       = reinterpret_cast<fss_create_fn>      (dlsym(s->dl, "fss_create"));
    s->destroy_fn      = reinterpret_cast<fss_destroy_fn>     (dlsym(s->dl, "fss_destroy"));
    s->get_endpoint_fn = reinterpret_cast<fss_get_endpoint_fn>(dlsym(s->dl, "fss_get_endpoint"));
    if (!s->create_fn || !s->destroy_fn || !s->get_endpoint_fn) {
        std::fprintf(stderr, "fss_inproc_transport_create: dlsym on %s: %s\n",
                     dll_path, dlerror());
        dlclose(s->dl);
        delete s;
        return nullptr;
    }

    s->transport.self         = s;
    s->transport.open         = inproc_open;
    s->transport.close        = inproc_close;
    s->transport.get_endpoint = inproc_get_endpoint;
    s->transport.bind         = inproc_bind;
    s->transport.send_to      = inproc_send_to;
    return &s->transport;
}

extern "C" void
fss_inproc_transport_destroy(fss_transport_t *t)
{
    if (!t) return;
    auto *s = static_cast<inproc_state *>(t->self);
    if (s->dl) dlclose(s->dl);
    delete s;
}
