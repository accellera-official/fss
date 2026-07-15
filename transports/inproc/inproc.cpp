/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * inproc.cpp — in-process FSS transport, built as a loadable PLUGIN.
 *
 * Exports the well-known transport factory symbols fss_transport_create /
 * fss_transport_destroy (fss/transport_abi.h); the host dlopens this module
 * and resolves them — it does not link us.  We in turn dlopen artefact
 * plugins (fss/artefact_abi.h: fss_create / fss_destroy / fss_get_endpoint).
 *
 * Multi-artefact: a transport holds a registry of opened nodes keyed by a
 * logical node name.  `open(name)` takes "<node>=<dll-path>": it dlopens the
 * dll, instantiates it as <node>, and registers it.  Locators are
 * "<node>/<endpoint>" (split at the first '/', so an endpoint name may itself
 * contain '/', e.g. "fss/sim").  bind() resolves the peer ONCE and installs
 * the outbound channel as the identity local->send = peer->receive (no shim,
 * no per-send lookup); send_to() is a one-shot resolve + deliver.
 */
#include "inproc.h"

#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>

namespace {

typedef fss_node_t     *(*fss_create_fn)      (fss_transport_t *, const char *);
typedef void            (*fss_destroy_fn)     (fss_node_t *);
typedef fss_endpoint_t *(*fss_get_endpoint_fn)(fss_node_t *, const char *);

/* One loaded artefact instance. */
struct node_entry {
    void                *dl              = nullptr;
    fss_create_fn        create_fn       = nullptr;
    fss_destroy_fn       destroy_fn      = nullptr;
    fss_get_endpoint_fn  get_endpoint_fn = nullptr;
    fss_node_t          *node            = nullptr;
};

struct inproc_state {
    std::map<std::string, node_entry> nodes;   /* node-name -> loaded artefact */
    fss_transport_t                   transport{};
};

/* Split a locator "<node>/<endpoint>" at the FIRST '/'.  Returns false if
 * there is no '/' (a locator must name a node).  `endpoint` keeps any further
 * '/' (so "spi/fss/sim" -> node "spi", endpoint "fss/sim"). */
bool split_locator(const char *locator, std::string &node, std::string &endpoint)
{
    if (!locator) return false;
    const char *slash = std::strchr(locator, '/');
    if (!slash) return false;
    node.assign(locator, slash - locator);
    endpoint.assign(slash + 1);
    return true;
}

/* Resolve a "<node>/<endpoint>" locator to the peer endpoint, or nullptr. */
fss_endpoint_t *resolve(inproc_state *s, const char *locator)
{
    std::string node, endpoint;
    if (!split_locator(locator, node, endpoint)) return nullptr;
    auto it = s->nodes.find(node);
    if (it == s->nodes.end()) return nullptr;
    return it->second.get_endpoint_fn(it->second.node, endpoint.c_str());
}

/* open("<node>=<dll-path>"): dlopen the dll, instantiate as <node>, register. */
fss_node_t *inproc_open(void *self, const char *name)
{
    auto *s = static_cast<inproc_state *>(self);
    if (!name) return nullptr;

    const char *eq = std::strchr(name, '=');
    if (!eq) {
        std::fprintf(stderr,
                     "fss_inproc: open: name '%s' must be \"<node>=<dll-path>\"\n", name);
        return nullptr;
    }
    std::string node_name(name, eq - name);
    std::string dll_path(eq + 1);
    if (s->nodes.count(node_name)) {
        std::fprintf(stderr, "fss_inproc: open: node '%s' already loaded\n",
                     node_name.c_str());
        return nullptr;
    }

    node_entry e;
    e.dl = dlopen(dll_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!e.dl) {
        std::fprintf(stderr, "fss_inproc: open: dlopen %s: %s\n",
                     dll_path.c_str(), dlerror());
        return nullptr;
    }
    e.create_fn       = reinterpret_cast<fss_create_fn>      (dlsym(e.dl, "fss_create"));
    e.destroy_fn      = reinterpret_cast<fss_destroy_fn>     (dlsym(e.dl, "fss_destroy"));
    e.get_endpoint_fn = reinterpret_cast<fss_get_endpoint_fn>(dlsym(e.dl, "fss_get_endpoint"));
    if (!e.create_fn || !e.destroy_fn || !e.get_endpoint_fn) {
        std::fprintf(stderr, "fss_inproc: open: dlsym on %s: %s\n",
                     dll_path.c_str(), dlerror());
        dlclose(e.dl);
        return nullptr;
    }

    e.node = e.create_fn(&s->transport, node_name.c_str());
    if (!e.node) {
        std::fprintf(stderr, "fss_inproc: open: fss_create failed for '%s'\n",
                     node_name.c_str());
        dlclose(e.dl);
        return nullptr;
    }
    s->nodes.emplace(std::move(node_name), e);
    return e.node;
}

void inproc_close(void *self, fss_node_t *node)
{
    auto *s = static_cast<inproc_state *>(self);
    for (auto it = s->nodes.begin(); it != s->nodes.end(); ++it) {
        if (it->second.node == node) {
            it->second.destroy_fn(node);
            if (it->second.dl) dlclose(it->second.dl);
            s->nodes.erase(it);
            return;
        }
    }
}

fss_endpoint_t *inproc_get_endpoint(void *self, fss_node_t *node, const char *endpoint_name)
{
    auto *s = static_cast<inproc_state *>(self);
    for (auto &kv : s->nodes) {
        if (kv.second.node == node)
            return kv.second.get_endpoint_fn(node, endpoint_name);
    }
    return nullptr;
}

int inproc_bind(void *self, fss_endpoint_t *local, const char *peer_locator)
{
    auto *s = static_cast<inproc_state *>(self);
    if (!local) return FSS_SEND_UNBOUND;
    fss_endpoint_t *peer = resolve(s, peer_locator);
    if (!peer) {
        std::fprintf(stderr, "fss_inproc: bind: peer locator '%s' did not resolve\n",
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
    fss_endpoint_t *peer = resolve(s, peer_locator);
    if (!peer)          return FSS_SEND_UNBOUND;
    if (!peer->receive) return FSS_SEND_NO_RECEIVER;
    return peer->receive(peer->self, carrier);
}

} // namespace

extern "C" FSS_EXPORT const char *
fss_transport_name(void)
{
    return "inproc";
}

extern "C" FSS_EXPORT fss_transport_t *
fss_transport_create(const char * /*config*/)
{
    auto *s = new inproc_state;
    s->transport.self         = s;
    s->transport.open         = inproc_open;
    s->transport.close        = inproc_close;
    s->transport.get_endpoint = inproc_get_endpoint;
    s->transport.bind         = inproc_bind;
    s->transport.set_sink     = nullptr;   /* in-proc bind already wires receive (transport_abi.h) */
    s->transport.send_to      = inproc_send_to;
    return &s->transport;
}

extern "C" FSS_EXPORT void
fss_transport_destroy(fss_transport_t *t)
{
    if (!t) return;
    auto *s = static_cast<inproc_state *>(t->self);
    /* Tear down every node we opened (destroy instance, dlclose its dll). */
    for (auto &kv : s->nodes) {
        if (kv.second.node) kv.second.destroy_fn(kv.second.node);
        if (kv.second.dl)   dlclose(kv.second.dl);
    }
    delete s;
}
