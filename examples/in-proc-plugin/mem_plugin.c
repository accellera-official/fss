/*
 * mem_plugin.c — target plugin (runnable PoC).
 *
 * Carrier-only: control and TLM streams dispatch on layout id.
 */

#include "include/fss_plugin.h"
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define MEM_BYTES 0x10000   /* 64 KiB */

struct fss_plugin_node {
    char    *name;
    uint8_t  bytes[MEM_BYTES];
};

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
fss_plugin_create(const char *name)
{
    fss_plugin_node_t *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->name = strdup(name);
    return n;
}

fss_plugin_carrier_handler_t
fss_plugin_carrier_handler(fss_plugin_node_t *n) { (void)n; return plugin_carrier_handler; }

void
fss_plugin_destroy(fss_plugin_node_t *n)
{
    free(n->name);
    free(n);
}
