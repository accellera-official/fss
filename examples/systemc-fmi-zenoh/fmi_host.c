/*
 * fmi_host.c — process B of the SystemC↔Zenoh↔FMI demo.
 *
 * Loads an FMI 3.0 FMU + its FSS plugin, exposes the FMU's
 * tlm-in stream as a Zenoh carrier queryable.  When the queryable
 * receives carrier wire bytes, it passes them straight through to
 * fmi3SetBinary, drives the FMU, and returns the response wire bytes.
 *
 * Listens on tcp/127.0.0.1:17449 in router mode; the SystemC
 * initiator connects to it.
 *
 * All paths use the carrier mechanism (Phase C).
 */

#include "../tlm-pingpong/zenoh_helpers.h"
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fmi3Functions.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>

#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VR_TLM_IN  0
#define VR_TLM_OUT 1

typedef struct {
    void              *fmu_dl;
    fmi3Instance       fmu;
    fmi3SetBinaryTYPE *setb;
    fmi3GetBinaryTYPE *getb;
    uint8_t           *wire_buf;
    size_t             wire_cap;
} fmi_state_t;

static struct {
    int             finalising;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
} shutdown_sig = { 0, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER };

/* ---- carrier TLM handler ----------------------------------------------- */

static int
on_tlm_carrier(void          *ctx,
               const uint8_t *req_wire,
               size_t         req_len,
               uint8_t       *resp_wire,
               size_t         resp_cap,
               size_t        *resp_len)
{
    fmi_state_t *fs = ctx;

    /* Pass carrier wire bytes straight through to fmi3SetBinary. */
    const fmi3ValueReference vr_in[]  = { VR_TLM_IN };
    const size_t             sz_in[]  = { req_len };
    const fmi3Binary         val_in[] = { req_wire };
    fs->setb(fs->fmu, vr_in, 1, sz_in, val_in, 1);

    const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
    size_t     sz_out[1];
    fmi3Binary val_out[1];
    fs->getb(fs->fmu, vr_out, 1, sz_out, val_out, 1);

    if (!val_out[0] || sz_out[0] == 0 || sz_out[0] > resp_cap) {
        *resp_len = 0;
        return -1;
    }
    memcpy(resp_wire, val_out[0], sz_out[0]);
    *resp_len = sz_out[0];
    return 0;
}

/* ---- carrier control handler ------------------------------------------- */

static int
on_control_carrier(void          *ctx,
                   const uint8_t *req_wire,
                   size_t         req_len,
                   uint8_t       *resp_wire,
                   size_t         resp_cap,
                   size_t        *resp_len)
{
    (void)ctx;
    if (req_len < 40) return -1;

    uint64_t meta_off, meta_size;
    memcpy(&meta_off,  req_wire + 24, 8);
    memcpy(&meta_size, req_wire + 32, 8);
    if (meta_off + meta_size > req_len) return -1;

    fss_layout_t *layout = fss_layout_decode_cbor(
        req_wire + meta_off, meta_size);
    if (!layout) return -1;

    fss_carrier_t req;
    if (fss_carrier_from_wire(req_wire, req_len, layout, &req) != 0) {
        fss_layout_destroy(layout);
        return -1;
    }

    if (req.id == fss_orch_layout_finalise()->id) {
        pthread_mutex_lock(&shutdown_sig.mu);
        shutdown_sig.finalising = 1;
        pthread_cond_signal(&shutdown_sig.cv);
        pthread_mutex_unlock(&shutdown_sig.mu);
    }

    const fss_layout_t *status_layout = fss_orch_layout_status();
    fss_carrier_t resp;
    fss_carrier_alloc(&resp, status_layout);
    ((fss_orch_status_payload_t *)resp.data_ptr)->status =
        (uint32_t)FSS_BASICS_STATUS_OK;

    uint64_t out_len64 = 0;
    int rc = fss_carrier_to_wire(&resp, status_layout,
                                 resp_wire, resp_cap, &out_len64);
    *resp_len = (size_t)out_len64;

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    fss_layout_destroy(layout);
    return rc;
}

/* ---- FMI plumbing ------------------------------------------------------ */

static void
log_cb(fmi3InstanceEnvironment env, fmi3Status status,
       fmi3String cat, fmi3String msg)
{
    (void)env; (void)cat;
    if (status != fmi3OK) fprintf(stderr, "[fmu] %s\n", msg);
}

/* ---- main -------------------------------------------------------------- */

int
main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <fmu.dylib> <plugin.dylib>\n", argv[0]);
        return 2;
    }
    setenv("FSS_PLUGIN_PATH", argv[2], 1);

    fmi_state_t fs = {0};
    fs.fmu_dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!fs.fmu_dl) { fprintf(stderr, "dlopen FMU: %s\n", dlerror()); return 1; }

    fmi3InstantiateCoSimulationTYPE *inst  = dlsym(fs.fmu_dl, "fmi3InstantiateCoSimulation");
    fmi3FreeInstanceTYPE            *freei = dlsym(fs.fmu_dl, "fmi3FreeInstance");
    fmi3EnterInitializationModeTYPE *einit = dlsym(fs.fmu_dl, "fmi3EnterInitializationMode");
    fmi3ExitInitializationModeTYPE  *xinit = dlsym(fs.fmu_dl, "fmi3ExitInitializationMode");
    fmi3TerminateTYPE               *term  = dlsym(fs.fmu_dl, "fmi3Terminate");
    fs.setb = dlsym(fs.fmu_dl, "fmi3SetBinary");
    fs.getb = dlsym(fs.fmu_dl, "fmi3GetBinary");
    if (!inst || !freei || !einit || !xinit || !term || !fs.setb || !fs.getb) {
        fprintf(stderr, "FMU missing required entry points\n");
        return 1;
    }

    fs.fmu = inst("fss_mem_via_zenoh", "0", "",
                  fmi3False, fmi3True, fmi3False, fmi3False,
                  NULL, 0, NULL, log_cb, NULL);
    if (!fs.fmu) { fprintf(stderr, "fmi3InstantiateCoSimulation failed\n"); return 1; }
    einit(fs.fmu, fmi3False, 0, 0, fmi3False, 0);
    xinit(fs.fmu);

    /* Pre-allocate response buffer: carrier wire size + headroom. */
    const fss_layout_t *bench_tlm = fss_plugin_bench_tlm_layout();
    fss_carrier_t dummy = {0};
    fs.wire_cap = (size_t)fss_carrier_wire_size(&dummy, bench_tlm) + 512;
    fs.wire_buf = malloc(fs.wire_cap);

    fss_pp_session_t *s = fss_pp_open("fmu_host", "listen",
                                       "tcp/127.0.0.1:17449");
    if (!s) { fprintf(stderr, "zenoh listen failed\n"); return 1; }

    fss_pp_serve_carrier(s, "fss/fmu_host/tlm-in",
                         on_tlm_carrier, &fs, fs.wire_cap);
    fss_pp_serve_carrier(s, "fss/fmu_host/control",
                         on_control_carrier, NULL, 256);

    printf("[fmi-host] ready, listening on tcp/127.0.0.1:17449\n");
    fflush(stdout);

    pthread_mutex_lock(&shutdown_sig.mu);
    while (!shutdown_sig.finalising) {
        pthread_cond_wait(&shutdown_sig.cv, &shutdown_sig.mu);
    }
    pthread_mutex_unlock(&shutdown_sig.mu);

    term(fs.fmu);
    freei(fs.fmu);
    fss_pp_close(s);
    free(fs.wire_buf);
    dlclose(fs.fmu_dl);

    printf("[fmi-host] exit\n");
    return 0;
}
