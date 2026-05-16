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
 *          ▼  fmi3SetBinary / fmi3GetBinary  (carrier wire form)
 *      FMU shell                     (e.g. fss_mem_fmu.dylib)
 *          │
 *          ▼  fss_plugin_carrier_handler_t
 *      FSS plugin                    (e.g. mem_plugin.dylib)
 *
 * All paths use the carrier mechanism (Phase C).
 */

#pragma once

#include <fmi3Functions.h>
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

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
    }

    ~fss_sc_fmi_wrapper() override
    {
        if (fmu_) {
            term_(fmu_);
            free_(fmu_);
        }
        fss_carrier_free(&req_);
        fss_carrier_free(&resp_);
        free(wire_buf_);
        if (dl_) dlclose(dl_);
    }

private:
    static void log_cb(fmi3InstanceEnvironment env, fmi3Status status,
                       fmi3String category, fmi3String message)
    {
        (void)env; (void)category; (void)status; (void)message;
    }

    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &)
    {
        bench_tlm_payload_t *p = (bench_tlm_payload_t *)req_.data_ptr;
        p->address   = (uint64_t)gp.get_address();
        p->size      = (uint32_t)gp.get_data_length();
        p->direction = gp.is_write() ? BENCH_TLM_DIR_WRITE : BENCH_TLM_DIR_READ;
        if (gp.is_write() && gp.get_data_length() <= sizeof(p->data)) {
            std::memcpy(p->data, gp.get_data_ptr(), gp.get_data_length());
        }

        uint64_t wire_len = 0;
        fss_carrier_to_wire(&req_, layout_, wire_buf_, wire_cap_, &wire_len);

        const fmi3ValueReference vr_in[]  = { 0 };
        const size_t             sz_in[]  = { (size_t)wire_len };
        const fmi3Binary         val_in[] = { wire_buf_ };
        setb_(fmu_, vr_in, 1, sz_in, val_in, 1);

        const fmi3ValueReference vr_out[] = { 1 };
        size_t     sz_out[1];
        fmi3Binary val_out[1];
        getb_(fmu_, vr_out, 1, sz_out, val_out, 1);

        /* Decode response wire bytes. */
        if (val_out[0] && sz_out[0] >= 40) {
            uint64_t meta_off, meta_size;
            std::memcpy(&meta_off,  (uint8_t *)val_out[0] + 24, 8);
            std::memcpy(&meta_size, (uint8_t *)val_out[0] + 32, 8);
            fss_layout_t *resp_layout = fss_layout_decode_cbor(
                (uint8_t *)val_out[0] + meta_off, meta_size);
            if (resp_layout) {
                fss_carrier_from_wire(val_out[0], sz_out[0], resp_layout, &resp_);
                fss_layout_destroy(resp_layout);
            }
        }

        const bench_tlm_payload_t *r = (const bench_tlm_payload_t *)resp_.data_ptr;
        if (gp.is_read() && r && gp.get_data_length() <= sizeof(r->data)) {
            std::memcpy(gp.get_data_ptr(), r->data, gp.get_data_length());
        }
        gp.set_response_status(
            r && r->status == (uint32_t)FSS_BASICS_STATUS_OK
                ? tlm::TLM_OK_RESPONSE
                : tlm::TLM_GENERIC_ERROR_RESPONSE);
    }

    void load_fmu(const std::string &path)
    {
        dl_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!dl_) throw std::runtime_error(dlerror());

        inst_  = (fmi3InstantiateCoSimulationTYPE *)
            dlsym(dl_, "fmi3InstantiateCoSimulation");
        free_  = (fmi3FreeInstanceTYPE *)dlsym(dl_, "fmi3FreeInstance");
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

        layout_   = fss_plugin_bench_tlm_layout();
        wire_cap_ = (size_t)fss_carrier_wire_size(&req_, layout_) + 256;
        wire_buf_ = (uint8_t *)malloc(wire_cap_);
        fss_carrier_alloc(&req_,  layout_);
        fss_carrier_alloc(&resp_, layout_);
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

    const fss_layout_t *layout_   = nullptr;
    uint8_t            *wire_buf_ = nullptr;
    size_t              wire_cap_ = 0;
    fss_carrier_t       req_      = {};
    fss_carrier_t       resp_     = {};
};
