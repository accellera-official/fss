/*
 * bench_fmi.c — TLM through an FMI 3.0 FMU shell wrapping an FSS plugin.
 *
 * Each transaction round-trips through:
 *   master encode CBOR  →  fmi3SetBinary  →  FMU decode CBOR
 *   →  in-proc plugin call
 *   →  FMU encode CBOR  →  fmi3GetBinary  →  master decode CBOR
 *
 * So this measures CBOR-encoded bags going through the FMI variable
 * boundary, in addition to the raw in-proc cost.
 */

#include "bench_common.h"

#include "../examples/in-proc-plugin/include/fss_plugin.h"

#include <fmi3Functions.h>
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/cbor.h>
#include <fss/layout.h>
#include <fss/tlm-fields.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VR_TLM_IN   0
#define VR_TLM_OUT  1

static void
log_cb(fmi3InstanceEnvironment env, fmi3Status status,
       fmi3String category, fmi3String message)
{
    (void)env; (void)category; (void)status; (void)message;
}

int
main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <fmu.dylib> <mem_plugin.dylib>\n", argv[0]);
        return 2;
    }
    setenv("FSS_PLUGIN_PATH", argv[2], 1);

    void *dl = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "%s\n", dlerror()); return 1; }

    fmi3InstantiateCoSimulationTYPE *inst = dlsym(dl, "fmi3InstantiateCoSimulation");
    fmi3FreeInstanceTYPE             *freei = dlsym(dl, "fmi3FreeInstance");
    fmi3EnterInitializationModeTYPE  *einit = dlsym(dl, "fmi3EnterInitializationMode");
    fmi3ExitInitializationModeTYPE   *xinit = dlsym(dl, "fmi3ExitInitializationMode");
    fmi3TerminateTYPE                *term  = dlsym(dl, "fmi3Terminate");
    fmi3SetBinaryTYPE                *setb  = dlsym(dl, "fmi3SetBinary");
    fmi3GetBinaryTYPE                *getb  = dlsym(dl, "fmi3GetBinary");
    if (!inst || !freei || !einit || !xinit || !term || !setb || !getb) return 1;

    fmi3Instance fmu = inst("fss_mem", "0", "", fmi3False, fmi3True,
                             fmi3False, fmi3False, NULL, 0, NULL, log_cb, NULL);
    if (!fmu) return 1;
    einit(fmu, fmi3False, 0, 0, fmi3False, 0);
    xinit(fmu);

    const uint64_t N = 100 * 1000;
    uint8_t  data[1] = { 0xa5 };

    /* Carrier wire form via FMI Binary variables.
     *
     * Master and FMU shell both build the same canonical bench-tlm
     * layout (content-addressed by id).  Master serialises a carrier
     * to wire form, fmi3SetBinary delivers the bytes, FMU shell
     * deserialises, calls the plugin's carrier_handler, serialises
     * the response, master fmi3GetBinary collects it. */
    fprintf(stderr, "[bench-fmi] using carrier wire form through FMI\n");

    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);
    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->size      = 1;
    p->direction = BENCH_TLM_DIR_WRITE;
    p->data[0]   = data[0];

    uint64_t wire_cap = fss_carrier_wire_size(&req, layout);
    uint8_t *wire     = malloc(wire_cap);

    /* Warm */
    for (uint64_t i = 0; i < 1000; i++) {
        p->address = i & 0x3fff;
        uint64_t wire_len = 0;
        fss_carrier_to_wire(&req, layout, wire, wire_cap, &wire_len);
        const fmi3ValueReference vr_in[] = { VR_TLM_IN };
        const size_t             sz_in[] = { wire_len };
        const fmi3Binary         val_in[] = { wire };
        setb(fmu, vr_in, 1, sz_in, val_in, 1);
        const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
        size_t       sz_out[1]; fmi3Binary val_out[1];
        getb(fmu, vr_out, 1, sz_out, val_out, 1);
    }

    uint64_t start = now_ns();
    for (uint64_t i = 0; i < N; i++) {
        p->address = i & 0x3fff;
        uint64_t wire_len = 0;
        fss_carrier_to_wire(&req, layout, wire, wire_cap, &wire_len);
        const fmi3ValueReference vr_in[] = { VR_TLM_IN };
        const size_t             sz_in[] = { wire_len };
        const fmi3Binary         val_in[] = { wire };
        setb(fmu, vr_in, 1, sz_in, val_in, 1);
        const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
        size_t       sz_out[1]; fmi3Binary val_out[1];
        getb(fmu, vr_out, 1, sz_out, val_out, 1);
    }
    uint64_t elapsed = now_ns() - start;
    report("FMI 3.0 + carrier wire form", N, elapsed);

    free(wire);
    fss_carrier_free(&req);
    fss_carrier_free(&resp);

    term(fmu);
    freei(fmu);
    dlclose(dl);
    return 0;
}
