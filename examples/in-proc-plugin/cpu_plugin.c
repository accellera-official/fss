/*
 * cpu_plugin.c — initiator plugin (runnable PoC).
 *
 * Carrier path (Phase C): control stream dispatches on layout id;
 * TLM issues use bench_tlm_payload_t directly.
 */

#include "include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/discovery.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>
#include <fss/orchestration.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

/* ----------------------------------------------------------------------- */

struct fss_plugin_node {
    char       *name;
    fss_bag_t   manifest;

    /* Peer wired to our tlm-out, set by a connect-port carrier. */
    fss_plugin_carrier_handler_t peer_carrier_handler;
    fss_plugin_node_t           *peer_node;
    char                        *peer_stream;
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
    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->address   = addr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_WRITE;
    p->data[0]   = value;

    n->peer_carrier_handler(n->peer_node, n->peer_stream, &req, &resp);

    const bench_tlm_payload_t *r = (const bench_tlm_payload_t *)resp.data_ptr;
    printf("  [cpu0] write @0x%llx = 0x%02x → status=%u\n",
           (unsigned long long)addr, value, r->status);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
}

static void
issue_one_read(fss_plugin_node_t *n, uint64_t addr)
{
    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->address   = addr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_READ;

    n->peer_carrier_handler(n->peer_node, n->peer_stream, &req, &resp);

    const bench_tlm_payload_t *r = (const bench_tlm_payload_t *)resp.data_ptr;
    printf("  [cpu0] read  @0x%llx       → status=%u, value=0x%02x\n",
           (unsigned long long)addr, r->status, r->data[0]);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
}

/* ----------------------------------------------------------------------- */

static int
on_control_carrier(fss_plugin_node_t   *n,
                   const fss_carrier_t *req,
                   fss_carrier_t       *resp)
{
    const fss_layout_t *status_layout = fss_orch_layout_status();
    fss_orch_status_payload_t *out = (fss_orch_status_payload_t *)resp->data_ptr;
    out->status = (uint32_t)FSS_BASICS_STATUS_OK;

    if (req->id == fss_orch_layout_connect_port()->id) {
        const fss_orch_connect_port_t *cp =
            (const fss_orch_connect_port_t *)req->data_ptr;
        const fss_inproc_endpoint_t *ep = NULL;
        sscanf(cp->peer.endpoint, "%p", (void **)&ep);
        n->peer_node           = ep ? ep->node            : NULL;
        n->peer_carrier_handler = ep ? ep->carrier_handler : NULL;
        free(n->peer_stream);
        n->peer_stream = strdup(cp->peer_port);
        printf("  [cpu0] connected tlm-out → %s.%s\n",
               cp->peer.name, cp->peer_port);
        return 0;
    }

    if (req->id == fss_orch_layout_start()->id) {
        printf("  [cpu0] running\n");
        if (n->peer_carrier_handler) {
            for (int i = 0; i < 4; i++)
                issue_one_tlm(n, 0x1000 + i, (uint8_t)(0xa0 + i));
            for (int i = 0; i < 4; i++)
                issue_one_read(n, 0x1000 + i);
        }
        return 0;
    }

    /* initialise / stop / finalise: ack OK */
    if (req->id == fss_orch_layout_initialise()->id ||
        req->id == fss_orch_layout_stop()->id       ||
        req->id == fss_orch_layout_finalise()->id) {
        return 0;
    }

    out->status = (uint32_t)FSS_BASICS_STATUS_UNSUPPORTED;
    return -1;
}

static int
plugin_carrier_handler(fss_plugin_node_t   *self,
                       const char          *stream_name,
                       const fss_carrier_t *req,
                       fss_carrier_t       *resp)
{
    if (strcmp(stream_name, "control") == 0)
        return on_control_carrier(self, req, resp);
    return -1;
}

/* ----------------------------------------------------------------------- */

fss_plugin_node_t *
fss_plugin_create(const char *name, const fss_bag_t *bootstrap)
{
    (void)bootstrap;
    fss_plugin_node_t *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->name = strdup(name);
    build_manifest(n);
    return n;
}

const fss_bag_t *
fss_plugin_manifest(fss_plugin_node_t *n) { return &n->manifest; }

fss_plugin_stream_handler_t
fss_plugin_handler(fss_plugin_node_t *n) { (void)n; return NULL; }

fss_plugin_carrier_handler_t
fss_plugin_carrier_handler(fss_plugin_node_t *n)
    { (void)n; return plugin_carrier_handler; }

void
fss_plugin_destroy(fss_plugin_node_t *n)
{
    fss_bag_clear(&n->manifest);
    free(n->name);
    free(n->peer_stream);
    free(n);
}
