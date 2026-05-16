/*
 * mem_plugin.c — target plugin (runnable PoC).
 */

#include "include/fss_plugin.h"
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/discovery.h>
#include <fss/fast-path-tlm.h>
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
/* Fast-path direct handler — same shape as on_tlm but with a flat POD
 * txn struct.  No bag traffic on the hot path. */

static void
on_tlm_direct(void *ctx, fss_fastpath_tlm_txn_t *t)
{
    fss_plugin_node_t *n = ctx;
    if (t->address + t->size > MEM_BYTES) { t->status = 1; return; }
    if (t->direction == FSS_FASTPATH_TLM_WRITE) {
        memcpy(n->bytes + t->address, t->data, t->size);
    } else {
        memcpy(t->data, n->bytes + t->address, t->size);
    }
    t->status = 0;
}

/* ----------------------------------------------------------------------- */

static int
on_tlm(fss_plugin_node_t *n, const fss_bag_t *req, fss_bag_t *resp)
{
    /* Fast-path probe: peer is asking whether we support direct
     * dispatch.  Reply with our handler + ctx; the peer will then
     * call on_tlm_direct() directly and bypass this slow path. */
    if (fss_bag_lookup(req, FSS_FASTPATH_TLM_PROBE_QNAME)) {
        fss_fastpath_tlm_handle_t h = {
            .handler = (uintptr_t)&on_tlm_direct,
            .ctx     = (uintptr_t)n,
        };
        fss_bag_set_fastpath_tlm_handle(resp, &h);
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
        return 0;
    }

    fss_tlm_address_t a; fss_tlm_size_t z; fss_tlm_direction_t dir;
    if (!fss_bag_get_tlm_address(req, &a)
     || !fss_bag_get_tlm_size   (req, &z)
     || !fss_bag_get_tlm_direction(req, &dir)) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_DECODE_ERROR);
        return 0;
    }
    if (a.offset + z.bytes > MEM_BYTES) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_SLAVE_ERROR);
        return 0;
    }
    if (dir == FSS_TLM_DIRECTION_WRITE) {
        const uint8_t *p; size_t plen;
        if (!fss_bag_get_tlm_payload(req, &p, &plen) || plen < z.bytes) {
            fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_DECODE_ERROR);
            return 0;
        }
        memcpy(n->bytes + a.offset, p, z.bytes);
    } else {
        fss_bag_set_tlm_payload(resp, n->bytes + a.offset, z.bytes);
    }
    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
    return 0;
}

static int
on_control(fss_plugin_node_t *n, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)n;
    if (fss_bag_lookup(req, "fss-community:lifecycle/initialise") ||
        fss_bag_lookup(req, "fss-community:lifecycle/start")      ||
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
    if (strcmp(stream_name, "tlm-in")  == 0) return on_tlm(self, req, resp);
    if (strcmp(stream_name, "control") == 0) return on_control(self, req, resp);
    return -1;
}

/* ----------------------------------------------------------------------- */
/* Carrier handler — the new path.                                         */
/*                                                                         */
/* Receivers branch on req->layout_id.  If it matches the canonical        */
/* bench-tlm layout, the payload is a bench_tlm_payload_t struct and we    */
/* can access fields by compile-time slot offsets.  No string lookups,     */
/* no bag walking, just: read the struct, do the work, write status.       */
/* ----------------------------------------------------------------------- */

static int
on_tlm_carrier(fss_plugin_node_t *n,
               const fss_carrier_t *req,
               fss_carrier_t       *resp)
{
    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();

    if (req->layout_id == bench_tlm->id) {
        /* Native fast path — payload IS bench_tlm_payload_t. */
        const bench_tlm_payload_t *in = (const bench_tlm_payload_t *)req->payload;
        bench_tlm_payload_t       *out = (bench_tlm_payload_t       *)resp->payload;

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

    /* Slow path: unknown layout.  A real implementation would walk
     * req->layout to extract fields by qname.  For the benchmark we
     * simply error. */
    if (resp->payload && resp->payload_len >= sizeof(uint32_t)) {
        *(uint32_t *)resp->payload = (uint32_t)FSS_BASICS_STATUS_UNSUPPORTED;
    }
    return -1;
}

static int
plugin_carrier_handler(fss_plugin_node_t   *self,
                       const char          *stream_name,
                       const fss_carrier_t *req,
                       fss_carrier_t       *resp)
{
    if (strcmp(stream_name, "tlm-in") == 0)
        return on_tlm_carrier(self, req, resp);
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
fss_plugin_handler(fss_plugin_node_t *n) { (void)n; return plugin_handler; }

fss_plugin_carrier_handler_t
fss_plugin_carrier_handler(fss_plugin_node_t *n) { (void)n; return plugin_carrier_handler; }

void
fss_plugin_destroy(fss_plugin_node_t *n)
{
    fss_bag_clear(&n->manifest);
    free(n->name);
    free(n);
}
