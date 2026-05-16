/*
 * cpu_plugin.c — initiator plugin (runnable PoC).
 *
 * Builds against fss-runtime-c.  Issues a few TLM transactions to
 * its peer when it receives a lifecycle/start command.
 */

#include "include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/discovery.h>
#include <fss/orchestration.h>
#include <fss/tlm-fields.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

/* ----------------------------------------------------------------------- */

struct fss_plugin_node {
    char       *name;
    fss_bag_t   manifest;

    /* Peer wired to our tlm-out, set by a connect-port command. */
    fss_plugin_stream_handler_t peer_handler;
    fss_plugin_node_t          *peer_node;
    char                       *peer_stream;
};

/* ----------------------------------------------------------------------- */

static void
build_manifest(fss_plugin_node_t *n)
{
    fss_basics_identity_t id = { .name = n->name, .version = "0.1.0" };
    fss_bag_set_basics_identity(&n->manifest, &id);

    fss_disc_stream_t s_ctrl = {
        .purpose        = "fss-community:orchestration/control",
        .transport_name = "control",
        .direction      = "in",
    };
    fss_disc_stream_t s_tlm = {
        .purpose        = "fss-community:tlm-fields/bus",
        .transport_name = "tlm-out",
        .direction      = "out",
    };
    fss_bag_add_disc_stream(&n->manifest, &s_ctrl);
    fss_bag_add_disc_stream(&n->manifest, &s_tlm);
}

/* ----------------------------------------------------------------------- */

static void
issue_one_tlm(fss_plugin_node_t *n, uint64_t addr, uint8_t value)
{
    fss_bag_t req = {0}, resp = {0};

    fss_tlm_address_t a = { .space = "system", .offset = addr };
    fss_tlm_size_t    z = { .bytes = 1 };
    uint8_t           data[1] = { value };

    fss_bag_set_tlm_address  (&req, &a);
    fss_bag_set_tlm_size     (&req, &z);
    fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
    fss_bag_set_tlm_payload  (&req, data, 1);

    /* THE HOT PATH — one indirect call. */
    n->peer_handler(n->peer_node, n->peer_stream, &req, &resp);

    fss_basics_status_t st;
    if (fss_bag_get_basics_status(&resp, &st)) {
        printf("  [cpu0] write @0x%llx = 0x%02x → %s\n",
               (unsigned long long)addr, value, fss_basics_status_str(st));
    }

    fss_bag_clear(&req);
    fss_bag_clear(&resp);
}

static void
issue_one_read(fss_plugin_node_t *n, uint64_t addr)
{
    fss_bag_t req = {0}, resp = {0};

    fss_tlm_address_t a = { .space = "system", .offset = addr };
    fss_tlm_size_t    z = { .bytes = 1 };

    fss_bag_set_tlm_address  (&req, &a);
    fss_bag_set_tlm_size     (&req, &z);
    fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_READ);

    n->peer_handler(n->peer_node, n->peer_stream, &req, &resp);

    fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
    fss_bag_get_basics_status(&resp, &st);
    const uint8_t *d = NULL; size_t dl = 0;
    if (fss_bag_get_tlm_payload(&resp, &d, &dl) && dl >= 1) {
        printf("  [cpu0] read  @0x%llx       → %s, value=0x%02x\n",
               (unsigned long long)addr, fss_basics_status_str(st), d[0]);
    } else {
        printf("  [cpu0] read  @0x%llx       → %s (no payload)\n",
               (unsigned long long)addr, fss_basics_status_str(st));
    }

    fss_bag_clear(&req);
    fss_bag_clear(&resp);
}

/* ----------------------------------------------------------------------- */

static int
on_control(fss_plugin_node_t *n,
           const fss_bag_t   *req,
           fss_bag_t         *resp)
{
    /* connect-port wires our tlm-out to a peer. */
    fss_orch_connect_port_t cp;
    if (fss_bag_get_orch_connect_port(req, &cp)) {
        const fss_inproc_endpoint_t *ep = NULL;
        sscanf(cp.peer.endpoint, "%p", (void **)&ep);
        n->peer_node    = ep ? ep->node    : NULL;
        n->peer_handler = ep ? ep->handler : NULL;
        n->peer_stream  = strdup(cp.peer_port);
        printf("  [cpu0] connected tlm-out → %s.%s\n",
               cp.peer.name, cp.peer_port);
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    if (fss_bag_lookup(req, "fss-community:lifecycle/start")) {
        printf("  [cpu0] running\n");
        if (n->peer_handler) {
            for (int i = 0; i < 4; i++) {
                issue_one_tlm(n, 0x1000 + i, (uint8_t)(0xa0 + i));
            }
            for (int i = 0; i < 4; i++) {
                issue_one_read(n, 0x1000 + i);
            }
        }
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    if (fss_bag_lookup(req, "fss-community:lifecycle/initialise") ||
        fss_bag_lookup(req, "fss-community:lifecycle/stop")       ||
        fss_bag_lookup(req, "fss-community:lifecycle/finalise")) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_UNSUPPORTED);
    return 0;
}

static int
plugin_handler(fss_plugin_node_t *self,
               const char        *stream_name,
               const fss_bag_t   *req,
               fss_bag_t         *resp)
{
    if (strcmp(stream_name, "control") == 0)
        return on_control(self, req, resp);
    return -1;
}

/* ----------------------------------------------------------------------- */

fss_plugin_node_t *
fss_plugin_create(const char *name, const fss_bag_t *bootstrap)
{
    (void)bootstrap;  /* cpu0 doesn't need parent ref for this demo */
    fss_plugin_node_t *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->name = strdup(name);
    build_manifest(n);
    return n;
}

const fss_bag_t *
fss_plugin_manifest(fss_plugin_node_t *n) { return &n->manifest; }

fss_plugin_stream_handler_t
fss_plugin_handler(fss_plugin_node_t *n) { (void)n; return plugin_handler; }

void
fss_plugin_destroy(fss_plugin_node_t *n)
{
    fss_bag_clear(&n->manifest);
    free(n->name);
    free(n->peer_stream);
    free(n);
}
