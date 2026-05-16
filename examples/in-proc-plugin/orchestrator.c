/*
 * orchestrator.c — root that loads two FSS plugins and wires them
 *                  together using the orchestration vocabulary.
 *
 * Sketch — types and functions reference the bag runtime and
 * generated orchestration helpers but the file is not buildable
 * end-to-end as written.
 */

#include "include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/orchestration.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct loaded_plugin {
    void                       *dl;
    fss_plugin_node_t          *node;
    fss_plugin_stream_handler_t handler;
    void                      (*destroy)(fss_plugin_node_t *);
    const fss_bag_t            *manifest;
    const char                 *name;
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
    fss_plugin_stream_handler_t (*handler)(fss_plugin_node_t *) =
        dlsym(p->dl, "fss_plugin_handler");
    void (*destroy)(fss_plugin_node_t *) = dlsym(p->dl, "fss_plugin_destroy");

    if (!create || !manifest || !handler || !destroy) return -1;

    p->node     = create(node_name, bootstrap);
    if (!p->node) return -1;
    p->manifest = manifest(p->node);
    p->handler  = handler(p->node);
    p->destroy  = destroy;
    p->name     = node_name;
    return 0;
}

/* ----------------------------------------------------------------------- */

/* Build the bootstrap bag a freshly-spawned plugin gets.
 * For this minimal demo neither plugin actually queries root; we
 * still set parent / config-source as the orchestration vocabulary
 * mandates. */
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

/* Send a "connect-port" command to a loaded plugin. */
static int
send_connect_port(loaded_plugin_t       *p,
                  const char            *local_port,
                  const loaded_plugin_t *peer,
                  const char            *peer_port,
                  const fss_inproc_endpoint_t *peer_ep)
{
    fss_bag_t cmd = {0}, ack = {0};

    fss_orch_peer_ref_t peer_ref = {0};
    snprintf(peer_ref.name,      sizeof peer_ref.name,      "%s", peer->name);
    snprintf(peer_ref.transport, sizeof peer_ref.transport, "in-proc");
    snprintf(peer_ref.endpoint,  sizeof peer_ref.endpoint,  "%p", (const void *)peer_ep);

    fss_orch_connect_port_t c = {0};
    snprintf(c.local_port, sizeof c.local_port, "%s", local_port);
    snprintf(c.peer_port,  sizeof c.peer_port,  "%s", peer_port);
    c.peer = peer_ref;
    fss_bag_set_orch_connect_port(&cmd, &c);

    int rc = p->handler(p->node, "control", &cmd, &ack);
    fss_bag_clear(&cmd);
    fss_bag_clear(&ack);
    return rc;
}

/* Send a lifecycle command. */
static int
send_lifecycle(loaded_plugin_t *p, const char *qname)
{
    fss_bag_t cmd = {0}, ack = {0};
    fss_bag_add(&cmd, qname, "0.1.0", "raw", NULL, 0);
    int rc = p->handler(p->node, "control", &cmd, &ack);
    fss_bag_clear(&cmd);
    fss_bag_clear(&ack);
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

    fss_inproc_endpoint_t root_ep = { .node = NULL, .handler = NULL };

    fss_bag_t bootstrap = {0};
    build_bootstrap(&bootstrap, &root_ep);

    loaded_plugin_t cpu = {0}, mem = {0};
    printf("[root] loading %s\n", argv[1]);
    if (load(&cpu, argv[1], "cpu0", &bootstrap)) return 1;
    printf("[root] loading %s\n", argv[2]);
    if (load(&mem, argv[2], "mem0", &bootstrap)) return 1;

    /* Construct the in-proc endpoint for mem (for the connect-port
     * we'll send to cpu). */
    fss_inproc_endpoint_t mem_ep = {
        .node    = mem.node,
        .handler = mem.handler,
    };

    /* Wire cpu's "tlm-out" port to mem's "tlm-in". */
    printf("[root] wiring cpu0.tlm-out → mem0.tlm-in\n");
    if (send_connect_port(&cpu, "tlm-out", &mem, "tlm-in", &mem_ep)) {
        fprintf(stderr, "connect-port failed\n");
        return 1;
    }

    /* Drive lifecycle. */
    printf("[root] lifecycle: initialise\n");
    send_lifecycle(&cpu, "fss-community:lifecycle/initialise");
    send_lifecycle(&mem, "fss-community:lifecycle/initialise");

    printf("[root] lifecycle: start\n");
    send_lifecycle(&mem, "fss-community:lifecycle/start");
    send_lifecycle(&cpu, "fss-community:lifecycle/start");

    printf("[root] lifecycle: stop\n");
    send_lifecycle(&cpu, "fss-community:lifecycle/stop");
    send_lifecycle(&mem, "fss-community:lifecycle/stop");

    printf("[root] lifecycle: finalise\n");
    send_lifecycle(&cpu, "fss-community:lifecycle/finalise");
    send_lifecycle(&mem, "fss-community:lifecycle/finalise");

    fss_bag_clear(&bootstrap);
    cpu.destroy(cpu.node);
    mem.destroy(mem.node);
    dlclose(cpu.dl); dlclose(mem.dl);
    printf("[root] done\n");
    return 0;
}
