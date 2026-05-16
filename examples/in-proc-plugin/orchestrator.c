/*
 * orchestrator.c — root that loads two FSS plugins and wires them
 *                  together using carrier-based orchestration (Phase C).
 *
 * Lifecycle and connect-port commands are sent as carriers using the
 * canonical layouts from orch_layouts.h.  Bootstrap is still a bag
 * (discovery concern, not orchestration).
 */

#include "include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>
#include <fss/orchestration.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct loaded_plugin {
    void                         *dl;
    fss_plugin_node_t            *node;
    fss_plugin_carrier_handler_t  carrier_handler;
    void                        (*destroy)(fss_plugin_node_t *);
    const fss_bag_t              *manifest;
    const char                   *name;
} loaded_plugin_t;

/* ----------------------------------------------------------------------- */

static int
load(loaded_plugin_t *p, const char *path, const char *node_name,
     const fss_bag_t *bootstrap)
{
    p->dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!p->dl) { fprintf(stderr, "%s\n", dlerror()); return -1; }

    fss_plugin_node_t *(*create)(const char *, const fss_bag_t *) =
        dlsym(p->dl, "fss_plugin_create");
    const fss_bag_t *(*manifest)(fss_plugin_node_t *) =
        dlsym(p->dl, "fss_plugin_manifest");
    fss_plugin_carrier_handler_t (*carrier_handler)(fss_plugin_node_t *) =
        dlsym(p->dl, "fss_plugin_carrier_handler");
    void (*destroy)(fss_plugin_node_t *) = dlsym(p->dl, "fss_plugin_destroy");

    if (!create || !manifest || !carrier_handler || !destroy) return -1;

    p->node            = create(node_name, bootstrap);
    if (!p->node) return -1;
    p->manifest        = manifest(p->node);
    p->carrier_handler = carrier_handler(p->node);
    p->destroy         = destroy;
    p->name            = node_name;
    return 0;
}

/* ----------------------------------------------------------------------- */

static void
build_bootstrap(fss_bag_t *bootstrap, const fss_inproc_endpoint_t *root_ep)
{
    fss_orch_peer_ref_t root_ref = {0};
    snprintf(root_ref.name,      sizeof root_ref.name,      "root");
    snprintf(root_ref.transport, sizeof root_ref.transport, "in-proc");
    snprintf(root_ref.endpoint,  sizeof root_ref.endpoint,  "%p", (const void *)root_ep);
    fss_bag_set_orch_parent       (bootstrap, &root_ref);
    fss_bag_set_orch_config_source(bootstrap, &root_ref);
}

/* Send a connect-port carrier to a loaded plugin. */
static int
send_connect_port(loaded_plugin_t             *p,
                  const char                  *local_port,
                  const loaded_plugin_t       *peer,
                  const char                  *peer_port,
                  const fss_inproc_endpoint_t *peer_ep)
{
    const fss_layout_t *layout = fss_orch_layout_connect_port();
    const fss_layout_t *status_layout = fss_orch_layout_status();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, status_layout);

    fss_orch_connect_port_t *cp = (fss_orch_connect_port_t *)req.data_ptr;
    snprintf(cp->local_port,     sizeof cp->local_port,     "%s", local_port);
    snprintf(cp->peer.name,      sizeof cp->peer.name,      "%s", peer->name);
    snprintf(cp->peer.transport, sizeof cp->peer.transport, "in-proc");
    snprintf(cp->peer.endpoint,  sizeof cp->peer.endpoint,  "%p", (const void *)peer_ep);
    snprintf(cp->peer_port,      sizeof cp->peer_port,      "%s", peer_port);
    cp->bidirectional = false;

    int rc = p->carrier_handler(p->node, "control", &req, &resp);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    return rc;
}

/* Send a lifecycle carrier. */
static int
send_lifecycle(loaded_plugin_t *p, const char *qname)
{
    const fss_layout_t *layout = fss_orch_layout_lifecycle(qname);
    const fss_layout_t *status_layout = fss_orch_layout_status();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, status_layout);

    int rc = p->carrier_handler(p->node, "control", &req, &resp);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    return rc;
}

/* ----------------------------------------------------------------------- */

int
main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <cpu-plugin.so> <mem-plugin.so>\n", argv[0]);
        return 2;
    }

    fss_inproc_endpoint_t root_ep = { .node = NULL, .handler = NULL,
                                      .carrier_handler = NULL };

    fss_bag_t bootstrap = {0};
    build_bootstrap(&bootstrap, &root_ep);

    loaded_plugin_t cpu = {0}, mem = {0};
    printf("[root] loading %s\n", argv[1]);
    if (load(&cpu, argv[1], "cpu0", &bootstrap)) return 1;
    printf("[root] loading %s\n", argv[2]);
    if (load(&mem, argv[2], "mem0", &bootstrap)) return 1;

    fss_inproc_endpoint_t mem_ep = {
        .node            = mem.node,
        .handler         = NULL,
        .carrier_handler = mem.carrier_handler,
    };

    printf("[root] wiring cpu0.tlm-out → mem0.tlm-in\n");
    if (send_connect_port(&cpu, "tlm-out", &mem, "tlm-in", &mem_ep)) {
        fprintf(stderr, "connect-port failed\n");
        return 1;
    }

    printf("[root] lifecycle: initialise\n");
    send_lifecycle(&cpu, FSS_LIFECYCLE_QNAME("initialise"));
    send_lifecycle(&mem, FSS_LIFECYCLE_QNAME("initialise"));

    printf("[root] lifecycle: start\n");
    send_lifecycle(&mem, FSS_LIFECYCLE_QNAME("start"));
    send_lifecycle(&cpu, FSS_LIFECYCLE_QNAME("start"));

    printf("[root] lifecycle: stop\n");
    send_lifecycle(&cpu, FSS_LIFECYCLE_QNAME("stop"));
    send_lifecycle(&mem, FSS_LIFECYCLE_QNAME("stop"));

    printf("[root] lifecycle: finalise\n");
    send_lifecycle(&cpu, FSS_LIFECYCLE_QNAME("finalise"));
    send_lifecycle(&mem, FSS_LIFECYCLE_QNAME("finalise"));

    fss_bag_clear(&bootstrap);
    cpu.destroy(cpu.node);
    mem.destroy(mem.node);
    dlclose(cpu.dl); dlclose(mem.dl);
    printf("[root] done\n");
    return 0;
}
