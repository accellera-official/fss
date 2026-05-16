/*
 * master.c — minimal FMI 3.0 importer driving an FSS-wrapped FMU.
 *
 * Mirrors the in-proc-plugin demo flow:
 *   - Load the FMU shared library.
 *   - Instantiate (the FMU loads the FSS plugin via FSS_PLUGIN_PATH).
 *   - Drive lifecycle.
 *   - Issue 4 TLM writes and 4 reads via Set/Get Binary on the
 *     FSS-bag-shaped Binary variables.
 *   - Tear down.
 *
 * Invocation:
 *   fss_fmi_master <fss_mem_fmu.dylib> <mem_plugin.dylib>
 */

#include <fmi3Functions.h>
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/cbor.h>
#include <fss/tlm-fields.h>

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
do_tlm_write(void *fmu, fmi3SetBinaryTYPE *set_bin, fmi3GetBinaryTYPE *get_bin,
             uint64_t addr, uint8_t value)
{
    fss_bag_t req = {0};
    fss_tlm_address_t a = { .space="system", .offset=addr };
    fss_tlm_size_t    z = { .bytes=1 };
    uint8_t           data[1] = { value };
    fss_bag_set_tlm_address(&req, &a);
    fss_bag_set_tlm_size(&req, &z);
    fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
    fss_bag_set_tlm_payload(&req, data, 1);

    uint8_t buf[2048]; size_t buf_len;
    fss_bag_encode_cbor(&req, buf, sizeof buf, &buf_len);
    const fmi3ValueReference vr_in[] = { VR_TLM_IN };
    const size_t             sz_in[] = { buf_len };
    const fmi3Binary         val_in[] = { buf };
    fmi3Status st = set_bin(fmu, vr_in, 1, sz_in, val_in, 1);

    /* Drain the response */
    const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
    size_t       sz_out[1];
    fmi3Binary   val_out[1];
    get_bin(fmu, vr_out, 1, sz_out, val_out, 1);
    fss_bag_t resp = {0};
    fss_bag_decode_cbor(val_out[0], sz_out[0], &resp);
    fss_basics_status_t rst = FSS_BASICS_STATUS_OTHER;
    fss_bag_get_basics_status(&resp, &rst);
    printf("[fmi-master] write @0x%llx = 0x%02x → %s\n",
           (unsigned long long)addr, value, fss_basics_status_str(rst));
    fss_bag_clear(&req); fss_bag_clear(&resp);
    (void)st;
    return 0;
}

static int
do_tlm_read(void *fmu, fmi3SetBinaryTYPE *set_bin, fmi3GetBinaryTYPE *get_bin,
            uint64_t addr)
{
    fss_bag_t req = {0};
    fss_tlm_address_t a = { .space="system", .offset=addr };
    fss_tlm_size_t    z = { .bytes=1 };
    fss_bag_set_tlm_address(&req, &a);
    fss_bag_set_tlm_size(&req, &z);
    fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_READ);

    uint8_t buf[2048]; size_t buf_len;
    fss_bag_encode_cbor(&req, buf, sizeof buf, &buf_len);
    const fmi3ValueReference vr_in[] = { VR_TLM_IN };
    const size_t             sz_in[] = { buf_len };
    const fmi3Binary         val_in[] = { buf };
    set_bin(fmu, vr_in, 1, sz_in, val_in, 1);

    const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
    size_t       sz_out[1];
    fmi3Binary   val_out[1];
    get_bin(fmu, vr_out, 1, sz_out, val_out, 1);
    fss_bag_t resp = {0};
    fss_bag_decode_cbor(val_out[0], sz_out[0], &resp);
    fss_basics_status_t rst = FSS_BASICS_STATUS_OTHER;
    fss_bag_get_basics_status(&resp, &rst);
    const uint8_t *d = NULL; size_t dl = 0;
    fss_bag_get_tlm_payload(&resp, &d, &dl);
    if (d && dl >= 1) {
        printf("[fmi-master] read  @0x%llx       → %s, value=0x%02x\n",
               (unsigned long long)addr, fss_basics_status_str(rst), d[0]);
    } else {
        printf("[fmi-master] read  @0x%llx       → %s (no payload)\n",
               (unsigned long long)addr, fss_basics_status_str(rst));
    }
    fss_bag_clear(&req); fss_bag_clear(&resp);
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

    /* Tell the FMU which plugin to load. */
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
    for (int i = 0; i < 4; i++) do_tlm_write(fmu, setb, getb, 0x1000+i, 0xa0+i);
    for (int i = 0; i < 4; i++) do_tlm_read (fmu, setb, getb, 0x1000+i);

    printf("[fmi-master] terminate\n");
    term(fmu);
    freei(fmu);
    dlclose(dl);
    printf("[fmi-master] done\n");
    return 0;
}
