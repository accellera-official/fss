/*
 * inproc.cpp — in-process FSS transport: dlopen + dlsym + dispatch.
 * One implementation of fss_transport_t (fss/transport_abi.h);
 * resolves an artefact's fss_create / fss_destroy / fss_get_endpoint
 * (fss/artefact_abi.h) and routes carriers in-process by direct
 * callback.  send() is locator-addressed: the transport maintains a
 * registry of name→endpoint populated by get_endpoint calls, and
 * delivers the carrier to the registered endpoint by name.
 */
#include "inproc.h"

#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace {

typedef fss_node_t *(*fss_create_fn)       (fss_transport_t *, const char *);
typedef void        (*fss_destroy_fn)      (fss_node_t *);
typedef fss_endpoint_t *(*fss_get_endpoint_fn) (fss_node_t *, const char *);

struct inproc_state {
    void            *dl              = nullptr;
    fss_create_fn    create_fn       = nullptr;
    fss_destroy_fn   destroy_fn      = nullptr;
    fss_get_endpoint_fn  get_endpoint_fn = nullptr;
    fss_transport_t  transport{};

    /* Registry: endpoint name → endpoint pointer, populated by
     * inproc_get_endpoint.  send() resolves dest from here. */
    std::unordered_map<std::string, fss_endpoint_t *> registry;
};

fss_node_t *inproc_open(void *self, const char *name)
{
    auto *s = static_cast<inproc_state *>(self);
    return s->create_fn(&s->transport, name);
}

void inproc_close(void *self, fss_node_t *node)
{
    auto *s = static_cast<inproc_state *>(self);
    s->destroy_fn(node);
}

fss_endpoint_t *inproc_get_endpoint(void *self, fss_node_t *node, const char *endpoint_name)
{
    auto *s = static_cast<inproc_state *>(self);
    fss_endpoint_t *ep = s->get_endpoint_fn(node, endpoint_name);
    if (ep && endpoint_name)
        s->registry[endpoint_name] = ep;
    return ep;
}

int inproc_send(void *self, const char *dest, fss_carrier_t *carrier)
{
    auto *s = static_cast<inproc_state *>(self);
    auto it = dest ? s->registry.find(dest) : s->registry.end();
    if (it == s->registry.end()) {
        std::fprintf(stderr,
                     "fss_inproc: send to unregistered dest '%s' — dropping\n",
                     dest ? dest : "(null)");
        return FSS_SEND_NO_DEST;
    }
    fss_endpoint_t *ep = it->second;
    if (!ep->receive) {
        std::fprintf(stderr,
                     "fss_inproc: endpoint '%s' has null receive — dropping\n",
                     dest);
        return FSS_SEND_NO_RECEIVER;
    }
    ep->receive(ep->self, carrier);
    return FSS_SEND_OK;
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
    s->transport.send         = inproc_send;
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
