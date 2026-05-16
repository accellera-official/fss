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

#include <fmi3Functions.h>
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/cbor.h>
#include <fss/fast-path-tlm.h>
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

    /* ---- FAST-PATH PROBE -----------------------------------------------
     * Send a probe bag through FMI Set/Get Binary.  The FMU shell
     * forwards it to the plugin; the plugin replies with its direct
     * handler.  Master decodes and uses it for the hot loop, bypassing
     * FMI entirely.  This works because in our setup the FMU+plugin
     * live in the same process as the master. */
    fss_fastpath_tlm_handler_t fast = NULL;
    void                      *fast_ctx = NULL;
    if (!getenv("FSS_DISABLE_FAST_PATH"))
    {
        fss_bag_t probe = {0};
        fss_bag_add(&probe, FSS_FASTPATH_TLM_PROBE_QNAME,
                    FSS_FASTPATH_TLM_VERSION, "raw", NULL, 0);
        uint8_t pbuf[256]; size_t plen;
        fss_bag_encode_cbor(&probe, pbuf, sizeof pbuf, &plen);
        const fmi3ValueReference vr_in[]  = { VR_TLM_IN  };
        const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
        const size_t             sz_in[]  = { plen };
        const fmi3Binary         val_in[] = { pbuf };
        setb(fmu, vr_in, 1, sz_in, val_in, 1);

        size_t       sz_out[1]; fmi3Binary val_out[1];
        getb(fmu, vr_out, 1, sz_out, val_out, 1);

        fss_bag_t reply = {0};
        fss_bag_decode_cbor(val_out[0], sz_out[0], &reply);
        fss_fastpath_tlm_handle_t h;
        if (fss_bag_get_fastpath_tlm_handle(&reply, &h)) {
            fast     = (fss_fastpath_tlm_handler_t)h.handler;
            fast_ctx = (void *)h.ctx;
            fprintf(stderr, "[bench-fmi] fast path enabled "
                            "(handler=%p ctx=%p)\n",
                            (void *)h.handler, (void *)h.ctx);
        }
        fss_bag_clear(&probe); fss_bag_clear(&reply);
    }

    if (fast) {
        /* Warm */
        for (uint64_t i = 0; i < 1000; i++) {
            fss_fastpath_tlm_txn_t t = {
                .address = i & 0x3fff, .size = 1,
                .direction = FSS_FASTPATH_TLM_WRITE,
                .data = data, .status = 0,
            };
            fast(fast_ctx, &t);
        }
        uint64_t start = now_ns();
        for (uint64_t i = 0; i < N; i++) {
            fss_fastpath_tlm_txn_t t = {
                .address = i & 0x3fff, .size = 1,
                .direction = FSS_FASTPATH_TLM_WRITE,
                .data = data, .status = 0,
            };
            fast(fast_ctx, &t);
        }
        report("FMI 3.0 (fast path direct)", N, now_ns() - start);

        term(fmu);
        freei(fmu);
        dlclose(dl);
        return 0;
    }

    /* No fast path — fall through to the original CBOR-via-Binary loop. */
    fprintf(stderr, "[bench-fmi] using CBOR slow path\n");

    /* Warm */
    for (uint64_t i = 0; i < 1000; i++) {
        fss_bag_t req = {0};
        fss_tlm_address_t a = { .space="system", .offset=i & 0x3fff };
        fss_tlm_size_t    z = { .bytes=1 };
        fss_bag_set_tlm_address(&req, &a);
        fss_bag_set_tlm_size(&req, &z);
        fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
        fss_bag_set_tlm_payload(&req, data, 1);
        uint8_t buf[2048]; size_t buf_len;
        fss_bag_encode_cbor(&req, buf, sizeof buf, &buf_len);
        const fmi3ValueReference vr_in[] = { VR_TLM_IN };
        const size_t             sz_in[] = { buf_len };
        const fmi3Binary         val_in[] = { buf };
        setb(fmu, vr_in, 1, sz_in, val_in, 1);
        const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
        size_t       sz_out[1]; fmi3Binary val_out[1];
        getb(fmu, vr_out, 1, sz_out, val_out, 1);
        fss_bag_clear(&req);
    }

    uint64_t start = now_ns();
    for (uint64_t i = 0; i < N; i++) {
        fss_bag_t req = {0};
        fss_tlm_address_t a = { .space="system", .offset=i & 0x3fff };
        fss_tlm_size_t    z = { .bytes=1 };
        fss_bag_set_tlm_address(&req, &a);
        fss_bag_set_tlm_size(&req, &z);
        fss_bag_set_tlm_direction(&req, FSS_TLM_DIRECTION_WRITE);
        fss_bag_set_tlm_payload(&req, data, 1);
        uint8_t buf[2048]; size_t buf_len;
        fss_bag_encode_cbor(&req, buf, sizeof buf, &buf_len);
        const fmi3ValueReference vr_in[] = { VR_TLM_IN };
        const size_t             sz_in[] = { buf_len };
        const fmi3Binary         val_in[] = { buf };
        setb(fmu, vr_in, 1, sz_in, val_in, 1);
        const fmi3ValueReference vr_out[] = { VR_TLM_OUT };
        size_t       sz_out[1]; fmi3Binary val_out[1];
        getb(fmu, vr_out, 1, sz_out, val_out, 1);
        fss_bag_clear(&req);
    }
    uint64_t elapsed = now_ns() - start;
    report("FMI 3.0 + CBOR + plugin", N, elapsed);

    term(fmu);
    freei(fmu);
    dlclose(dl);
    return 0;
}
