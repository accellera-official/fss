/*
 * master.c — minimal FMI 3.0 importer driving an FSS-wrapped FMU.
 *
 * Mirrors the in-proc-plugin demo flow:
 *   - Load the FMU shared library.
 *   - Instantiate (the FMU loads the FSS plugin via FSS_PLUGIN_PATH).
 *   - Drive lifecycle.
 *   - Issue 4 TLM writes and 4 reads via fmi3SetBinary/fmi3GetBinary
 *     using carrier wire form (Phase C).
 *   - Tear down.
 *
 * Invocation:
 *   fss_fmi_master <fss_mem_fmu.dylib> <mem_plugin.dylib>
 */

#include <fmi3Functions.h>
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fss/carrier.h>
#include <fss/layout.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VR_TLM_IN   0
#define VR_TLM_OUT  1

/* ---- log callback ------------------------------------------------------ */

static void
log_cb(fmi3InstanceEnvironment env, fmi3Status status,
       fmi3String category, fmi3String message)
{
    (void)env; (void)category;
    fprintf(stderr, "[fmu/%d] %s\n", (int)status, message);
}

/* ---- helpers ----------------------------------------------------------- */

static int
do_tlm(void *fmu, fmi3SetBinaryTYPE *set_bin, fmi3GetBinaryTYPE *get_bin,
       uint64_t addr, uint8_t value, int is_write)
{
    const fss_layout_t *layout = fss_plugin_bench_tlm_layout();

    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    bench_tlm_payload_t *p = (bench_tlm_payload_t *)req.data_ptr;
    p->address   = addr;
    p->size      = 1;
    p->direction = is_write ? BENCH_TLM_DIR_WRITE : BENCH_TLM_DIR_READ;
    if (is_write) p->data[0] = value;

    uint64_t wire_cap = fss_carrier_wire_size(&req, layout);
    uint8_t *wire     = malloc(wire_cap);
    uint64_t wire_len = 0;
    fss_carrier_to_wire(&req, layout, wire, wire_cap, &wire_len);

    const fmi3ValueReference vr_in[]  = { VR_TLM_IN };
    const size_t             sz_in[]  = { (size_t)wire_len };
    const fmi3Binary         val_in[] = { wire };
    set_bin(fmu, vr_in, 1, sz_in, val_in, 1);
    free(wire);

    const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
    size_t     sz_out[1];
    fmi3Binary val_out[1];
    get_bin(fmu, vr_out, 1, sz_out, val_out, 1);

    if (val_out[0] && sz_out[0] >= 40) {
        uint64_t meta_off, meta_size;
        memcpy(&meta_off,  (uint8_t *)val_out[0] + 24, 8);
        memcpy(&meta_size, (uint8_t *)val_out[0] + 32, 8);
        fss_layout_t *resp_layout = fss_layout_decode_cbor(
            (uint8_t *)val_out[0] + meta_off, meta_size);
        if (resp_layout) {
            fss_carrier_from_wire(val_out[0], sz_out[0], resp_layout, &resp);
            fss_layout_destroy(resp_layout);
        }
    }

    const bench_tlm_payload_t *r = (const bench_tlm_payload_t *)resp.data_ptr;
    if (is_write) {
        printf("[fmi-master] write @0x%llx = 0x%02x → status=%u\n",
               (unsigned long long)addr, value, r ? r->status : 0xffffffff);
    } else {
        printf("[fmi-master] read  @0x%llx       → status=%u, value=0x%02x\n",
               (unsigned long long)addr, r ? r->status : 0xffffffff,
               r ? r->data[0] : 0);
    }

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    return 0;
}

/* ----------------------------------------------------------------------- */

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

    fmi3InstantiateCoSimulationTYPE *inst  = dlsym(dl, "fmi3InstantiateCoSimulation");
    fmi3FreeInstanceTYPE            *freei = dlsym(dl, "fmi3FreeInstance");
    fmi3EnterInitializationModeTYPE *einit = dlsym(dl, "fmi3EnterInitializationMode");
    fmi3ExitInitializationModeTYPE  *xinit = dlsym(dl, "fmi3ExitInitializationMode");
    fmi3TerminateTYPE               *term  = dlsym(dl, "fmi3Terminate");
    fmi3SetBinaryTYPE               *setb  = dlsym(dl, "fmi3SetBinary");
    fmi3GetBinaryTYPE               *getb  = dlsym(dl, "fmi3GetBinary");

    if (!inst || !freei || !einit || !xinit || !term || !setb || !getb) {
        fprintf(stderr, "FMU missing required entry points\n");
        return 1;
    }

    printf("[fmi-master] instantiating FMU\n");
    fmi3Instance fmu = inst("fss_mem", "0", "", fmi3False, fmi3True,
                             fmi3False, fmi3False, NULL, 0, NULL, log_cb, NULL);
    if (!fmu) { fprintf(stderr, "instantiate failed\n"); return 1; }

    printf("[fmi-master] init\n");
    einit(fmu, fmi3False, 0.0, 0.0, fmi3False, 0.0);
    xinit(fmu);

    printf("[fmi-master] running\n");
    for (int i = 0; i < 4; i++) do_tlm(fmu, setb, getb, 0x1000+i, 0xa0+i, 1);
    for (int i = 0; i < 4; i++) do_tlm(fmu, setb, getb, 0x1000+i, 0,      0);

    printf("[fmi-master] terminate\n");
    term(fmu);
    freei(fmu);
    dlclose(dl);
    printf("[fmi-master] done\n");
    return 0;
}
