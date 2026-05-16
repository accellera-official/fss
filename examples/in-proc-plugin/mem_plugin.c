/*
 * mem_plugin.c — target plugin (runnable PoC).
 */

#include "include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/discovery.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>
#include <fss/orchestration.h>
#include <fss/tlm-fields.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define MEM_BYTES 0x10000   /* 64 KiB */

struct fss_plugin_node {
    char       *name;
    fss_bag_t   manifest;
    uint8_t     bytes[MEM_BYTES];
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
        .transport_name = "tlm-in",
        .direction      = "in",
    };
    fss_bag_add_disc_stream(&n->manifest, &s_ctrl);
    fss_bag_add_disc_stream(&n->manifest, &s_tlm);
}

/* ----------------------------------------------------------------------- */

static int
on_tlm_carrier(fss_plugin_node_t *n,
               const fss_carrier_t *req,
               fss_carrier_t       *resp)
{
    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();

    if (req->id == bench_tlm->id) {
        const bench_tlm_payload_t *in  = (const bench_tlm_payload_t *)req->data_ptr;
        bench_tlm_payload_t       *out = (bench_tlm_payload_t       *)resp->data_ptr;

        if (in->address + in->size > MEM_BYTES) {
            out->status = (uint32_t)FSS_BASICS_STATUS_SLAVE_ERROR;
            return 0;
        }
        if (in->direction == BENCH_TLM_DIR_WRITE) {
            memcpy(n->bytes + in->address, in->data, in->size);
        } else {
            memcpy(out->data, n->bytes + in->address, in->size);
        }
        out->status = (uint32_t)FSS_BASICS_STATUS_OK;
        return 0;
    }

    if (resp->data_ptr && resp->data_size >= sizeof(uint32_t)) {
        *(uint32_t *)resp->data_ptr = (uint32_t)FSS_BASICS_STATUS_UNSUPPORTED;
    }
    return -1;
}

static int
on_control_carrier(fss_plugin_node_t   *n,
                   const fss_carrier_t *req,
                   fss_carrier_t       *resp)
{
    (void)n;
    fss_orch_status_payload_t *out = (fss_orch_status_payload_t *)resp->data_ptr;
    out->status = (uint32_t)FSS_BASICS_STATUS_OK;

    if (req->id == fss_orch_layout_initialise()->id ||
        req->id == fss_orch_layout_start()->id      ||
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
    if (strcmp(stream_name, "tlm-in")  == 0) return on_tlm_carrier(self, req, resp);
    if (strcmp(stream_name, "control") == 0) return on_control_carrier(self, req, resp);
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
fss_plugin_carrier_handler(fss_plugin_node_t *n) { (void)n; return plugin_carrier_handler; }

void
fss_plugin_destroy(fss_plugin_node_t *n)
{
    fss_bag_clear(&n->manifest);
    free(n->name);
    free(n);
}

