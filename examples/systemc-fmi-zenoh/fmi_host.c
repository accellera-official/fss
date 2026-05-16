/*
 * fmi_host.c — process B of the SystemC↔Zenoh↔FMI demo.
 *
 * Loads an FMI 3.0 FMU + its FSS plugin, exposes the FMU's
 * tlm-in stream as a Zenoh queryable.  When the queryable receives
 * a bag-shaped query, it re-encodes the bag as CBOR for FMI's
 * Set/GetBinary, drives the FMU, and returns the response bag.
 *
 * Listens on tcp/127.0.0.1:17449 in router mode; the SystemC
 * initiator connects to it.
 */

#include "../tlm-pingpong/zenoh_helpers.h"

#include <fmi3Functions.h>
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/cbor.h>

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
    void                            *fmu_dl;
    fmi3Instance                     fmu;
    fmi3SetBinaryTYPE               *setb;
    fmi3GetBinaryTYPE               *getb;
} fmi_state_t;

/* Shared shutdown signal between the control handler and main(). */
static struct {
    int             finalising;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
} shutdown_sig = { 0, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER };

/* ---- handlers ---------------------------------------------------------- */

static int
on_tlm(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    fmi_state_t *fs = ctx;

    /* Re-encode the request bag as CBOR for fmi3SetBinary.  (The
     * Zenoh helper already decoded it for us; for a leaner variant
     * we'd avoid this round-trip and pass the raw CBOR bytes
     * straight through.) */
    uint8_t buf[8192];
    size_t  len;
    if (fss_bag_encode_cbor(req, buf, sizeof buf, &len) != 0) {
        fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OTHER);
        return 0;
    }

    const fmi3ValueReference vr_in[]  = { VR_TLM_IN  };
    const size_t             sz_in[]  = { len };
    const fmi3Binary         val_in[] = { buf };
    fs->setb(fs->fmu, vr_in, 1, sz_in, val_in, 1);

    const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
    size_t       sz_out[1];
    fmi3Binary   val_out[1];
    fs->getb(fs->fmu, vr_out, 1, sz_out, val_out, 1);

    fss_bag_decode_cbor(val_out[0], sz_out[0], resp);
    return 0;
}

static int
on_control(void *ctx, const fss_bag_t *req, fss_bag_t *resp)
{
    (void)ctx;
    if (fss_bag_lookup(req, "fss-community:lifecycle/finalise")) {
        pthread_mutex_lock(&shutdown_sig.mu);
        shutdown_sig.finalising = 1;
        pthread_cond_signal(&shutdown_sig.cv);
        pthread_mutex_unlock(&shutdown_sig.mu);
    }
    fss_bag_set_basics_status(resp, FSS_BASICS_STATUS_OK);
    return 0;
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
    fmi3FreeInstanceTYPE             *freei = dlsym(fs.fmu_dl, "fmi3FreeInstance");
    fmi3EnterInitializationModeTYPE  *einit = dlsym(fs.fmu_dl, "fmi3EnterInitializationMode");
    fmi3ExitInitializationModeTYPE   *xinit = dlsym(fs.fmu_dl, "fmi3ExitInitializationMode");
    fmi3TerminateTYPE                *term  = dlsym(fs.fmu_dl, "fmi3Terminate");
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

    /* Listen on Zenoh as a router; the SystemC initiator connects. */
    fss_pp_session_t *s = fss_pp_open("fmu_host", "listen",
                                       "tcp/127.0.0.1:17449");
    if (!s) { fprintf(stderr, "zenoh listen failed\n"); return 1; }

    fss_pp_serve(s, "fss/fmu_host/tlm-in",  on_tlm, &fs);
    fss_pp_serve(s, "fss/fmu_host/control", on_control, NULL);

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
    dlclose(fs.fmu_dl);

    printf("[fmi-host] exit\n");
    return 0;
}
