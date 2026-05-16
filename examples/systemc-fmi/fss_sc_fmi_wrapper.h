/*
 * fss_sc_fmi_wrapper.h — SystemC sc_module that exposes a TLM-2.0
 *                        target socket and routes transactions
 *                        through an FMI 3.0 FMU.
 *
 *      sc_main initiator
 *          │
 *          ▼  TLM-2.0 b_transport
 *      fss_sc_fmi_wrapper            (this class)
 *          │
 *          ▼  fmi3SetBinary / fmi3GetBinary  (CBOR-encoded FSS bag)
 *      FMU shell                     (e.g. fss_mem_fmu.dylib)
 *          │
 *          ▼  fss_plugin_stream_handler_t
 *      FSS plugin                    (e.g. mem_plugin.dylib)
 *
 * The fast-path probe (FSS_FASTPATH_TLM_PROBE_QNAME) goes through
 * the same chain.  If the plugin offers a flat-struct handler, the
 * FMU shell forwards it through, this wrapper extracts it, and
 * subsequent b_transport calls bypass FMI entirely.
 *
 * In other words: FSS arranges for SystemC and FMI to talk via
 * one unified abstraction, with FMI's Binary-variable mechanism
 * carrying the bags only as long as it has to.
 */

#pragma once

#include <fmi3Functions.h>
#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/cbor.h>
#include <fss/fast-path-tlm.h>
#include <fss/tlm-fields.h>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <stdexcept>
#include <string>

class fss_sc_fmi_wrapper : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<fss_sc_fmi_wrapper> target_socket;

    SC_HAS_PROCESS(fss_sc_fmi_wrapper);

    fss_sc_fmi_wrapper(sc_core::sc_module_name n, const std::string &fmu_path)
        : sc_core::sc_module(n)
        , target_socket("target_socket")
    {
        target_socket.register_b_transport(this,
            &fss_sc_fmi_wrapper::b_transport);

        load_fmu(fmu_path);
        einit_(fmu_, fmi3False, 0.0, 0.0, fmi3False, 0.0);
        xinit_(fmu_);

        probe_fast_path();
    }

    ~fss_sc_fmi_wrapper() override
    {
        if (fmu_) {
            term_(fmu_);
            free_(fmu_);
        }
        if (dl_) dlclose(dl_);
    }

private:
    static void log_cb(fmi3InstanceEnvironment env, fmi3Status status,
                       fmi3String category, fmi3String message)
    {
        (void)env; (void)category; (void)status; (void)message;
        /* Silent — the wrapper's own logs go to stderr. */
    }

    /* ------- TLM-2.0 entry: b_transport ------------------------------ */

    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &)
    {
        /* Fast path: if the plugin (through the FMU) gave us a direct
         * handler, dispatch to it without touching FMI on the hot path. */
        if (fast_path_) {
            fss_fastpath_tlm_txn_t txn = {
                .address   = (uint64_t)gp.get_address(),
                .size      = (uint64_t)gp.get_data_length(),
                .direction = gp.is_write()
                    ? FSS_FASTPATH_TLM_WRITE
                    : FSS_FASTPATH_TLM_READ,
                .data      = gp.get_data_ptr(),
                .status    = 0,
            };
            fast_path_(fast_path_ctx_, &txn);
            gp.set_response_status(txn.status == 0
                ? tlm::TLM_OK_RESPONSE
                : tlm::TLM_GENERIC_ERROR_RESPONSE);
            return;
        }

        /* Slow path: build a bag, encode CBOR, fmi3SetBinary, then
         * fmi3GetBinary the response, decode CBOR. */
        FSS_BAG_STACK_DEFINE(req,  8, 256);

        fss_tlm_address_t a { /*.space=*/ "system",
                              /*.offset=*/ gp.get_address() };
        fss_tlm_size_t    z { /*.bytes=*/  gp.get_data_length() };

        fss_bag_set_tlm_address(&req, &a);
        fss_bag_set_tlm_size(&req, &z);
        fss_bag_set_tlm_direction(&req, gp.is_write()
            ? FSS_TLM_DIRECTION_WRITE
            : FSS_TLM_DIRECTION_READ);
        if (gp.is_write()) {
            fss_bag_set_tlm_payload(&req,
                gp.get_data_ptr(), gp.get_data_length());
        }

        uint8_t cbor_in[2048];
        size_t  cbor_in_len;
        fss_bag_encode_cbor(&req, cbor_in, sizeof cbor_in, &cbor_in_len);

        const fmi3ValueReference vr_in[]  = { 0 /* VR_TLM_IN  */ };
        const fmi3ValueReference vr_out[] = { 1 /* VR_TLM_OUT */ };
        const size_t             sz_in[]  = { cbor_in_len };
        const fmi3Binary         val_in[] = { cbor_in };
        setb_(fmu_, vr_in, 1, sz_in, val_in, 1);

        size_t       sz_out[1];
        fmi3Binary   val_out[1];
        getb_(fmu_, vr_out, 1, sz_out, val_out, 1);

        fss_bag_t resp = {0};
        fss_bag_decode_cbor(val_out[0], sz_out[0], &resp);

        fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
        fss_bag_get_basics_status(&resp, &st);

        if (gp.is_read()) {
            const uint8_t *d = nullptr; size_t dl = 0;
            if (fss_bag_get_tlm_payload(&resp, &d, &dl) && d) {
                std::memcpy(gp.get_data_ptr(), d,
                            std::min(dl, (size_t)gp.get_data_length()));
            }
        }
        gp.set_response_status(
            st == FSS_BASICS_STATUS_OK
                ? tlm::TLM_OK_RESPONSE
                : tlm::TLM_GENERIC_ERROR_RESPONSE);

        fss_bag_clear(&req);
        fss_bag_clear(&resp);
    }

    /* ------- Probe: ask the plugin (through the FMU) for fast path --- */

    void probe_fast_path()
    {
        if (std::getenv("FSS_DISABLE_FAST_PATH")) {
            std::fprintf(stderr,
                "[fss_sc_fmi_wrapper] FSS_DISABLE_FAST_PATH set; "
                "using bag/CBOR through FMI\n");
            return;
        }

        FSS_BAG_STACK_DEFINE(probe, 4, 64);
        fss_bag_add(&probe, FSS_FASTPATH_TLM_PROBE_QNAME,
                    FSS_FASTPATH_TLM_VERSION, "raw", nullptr, 0);

        uint8_t cbor_in[256]; size_t cbor_in_len;
        fss_bag_encode_cbor(&probe, cbor_in, sizeof cbor_in, &cbor_in_len);

        const fmi3ValueReference vr_in[]  = { 0 };
        const fmi3ValueReference vr_out[] = { 1 };
        const size_t             sz_in[]  = { cbor_in_len };
        const fmi3Binary         val_in[] = { cbor_in };
        setb_(fmu_, vr_in, 1, sz_in, val_in, 1);

        size_t       sz_out[1];
        fmi3Binary   val_out[1];
        getb_(fmu_, vr_out, 1, sz_out, val_out, 1);

        fss_bag_t reply = {0};
        fss_bag_decode_cbor(val_out[0], sz_out[0], &reply);

        fss_fastpath_tlm_handle_t h;
        if (fss_bag_get_fastpath_tlm_handle(&reply, &h)) {
            fast_path_     = (fss_fastpath_tlm_handler_t)h.handler;
            fast_path_ctx_ = (void *)h.ctx;
            std::fprintf(stderr,
                "[fss_sc_fmi_wrapper] fast path enabled "
                "(handler=%p ctx=%p)\n",
                (void *)h.handler, (void *)h.ctx);
        } else {
            std::fprintf(stderr,
                "[fss_sc_fmi_wrapper] FMU/plugin does not offer fast path; "
                "using FMI Binary-variable bag dispatch\n");
        }

        fss_bag_clear(&probe);
        fss_bag_clear(&reply);
    }

    /* ------- FMU loading boilerplate ---------------------------------- */

    void load_fmu(const std::string &path)
    {
        dl_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!dl_) throw std::runtime_error(dlerror());

        inst_ = (fmi3InstantiateCoSimulationTYPE *)
            dlsym(dl_, "fmi3InstantiateCoSimulation");
        free_ = (fmi3FreeInstanceTYPE *)dlsym(dl_, "fmi3FreeInstance");
        einit_ = (fmi3EnterInitializationModeTYPE *)
            dlsym(dl_, "fmi3EnterInitializationMode");
        xinit_ = (fmi3ExitInitializationModeTYPE *)
            dlsym(dl_, "fmi3ExitInitializationMode");
        term_  = (fmi3TerminateTYPE *)dlsym(dl_, "fmi3Terminate");
        setb_  = (fmi3SetBinaryTYPE *)dlsym(dl_, "fmi3SetBinary");
        getb_  = (fmi3GetBinaryTYPE *)dlsym(dl_, "fmi3GetBinary");
        if (!inst_ || !free_ || !einit_ || !xinit_ || !term_ || !setb_ || !getb_) {
            throw std::runtime_error("FMU missing required entry points");
        }

        fmu_ = inst_("fss_mem_via_systemc", "0", "",
                     fmi3False, fmi3True, fmi3False, fmi3False,
                     nullptr, 0, nullptr, &log_cb, nullptr);
        if (!fmu_) throw std::runtime_error("fmi3InstantiateCoSimulation failed");
    }

    void *dl_ = nullptr;
    fmi3Instance fmu_ = nullptr;

    fmi3InstantiateCoSimulationTYPE *inst_  = nullptr;
    fmi3FreeInstanceTYPE            *free_  = nullptr;
    fmi3EnterInitializationModeTYPE *einit_ = nullptr;
    fmi3ExitInitializationModeTYPE  *xinit_ = nullptr;
    fmi3TerminateTYPE               *term_  = nullptr;
    fmi3SetBinaryTYPE               *setb_  = nullptr;
    fmi3GetBinaryTYPE               *getb_  = nullptr;

    fss_fastpath_tlm_handler_t  fast_path_     = nullptr;
    void                       *fast_path_ctx_ = nullptr;
};
