/*
 * fss_sc_wrapper.h — SystemC sc_module wrapping an FSS in-proc plugin.
 *
 * Exposes the wrapped plugin's carrier stream as a TLM-2.0
 * simple_target_socket so any SystemC initiator can talk to it
 * unchanged.  The wrapper translates between TLM-2.0 generic
 * payloads and bench_tlm_payload_t carriers.
 *
 * All paths — lifecycle and TLM — use the carrier mechanism (Phase C).
 */

#pragma once

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include "../in-proc-plugin/include/fss_plugin.h"
#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <iostream>
#include <stdexcept>
#include <string>

class fss_sc_wrapper : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<fss_sc_wrapper> target_socket;

    SC_HAS_PROCESS(fss_sc_wrapper);

    fss_sc_wrapper(sc_core::sc_module_name n, const std::string &plugin_path)
        : sc_core::sc_module(n)
        , target_socket("target_socket")
    {
        target_socket.register_b_transport(this, &fss_sc_wrapper::b_transport);
        load_plugin(plugin_path);
        send_lifecycle(FSS_LIFECYCLE_QNAME("initialise"));
        send_lifecycle(FSS_LIFECYCLE_QNAME("start"));
    }

    ~fss_sc_wrapper() override
    {
        if (plugin_node_ && plugin_destroy_) {
            send_lifecycle(FSS_LIFECYCLE_QNAME("stop"));
            send_lifecycle(FSS_LIFECYCLE_QNAME("finalise"));
            plugin_destroy_(plugin_node_);
        }
        fss_carrier_free(&carrier_req_);
        fss_carrier_free(&carrier_resp_);
        if (dl_) dlclose(dl_);
    }

private:
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &delay)
    {
        (void)delay;

        bench_tlm_payload_t *in  = (bench_tlm_payload_t *)carrier_req_.data_ptr;
        bench_tlm_payload_t *out = (bench_tlm_payload_t *)carrier_resp_.data_ptr;

        in->address   = (uint64_t)gp.get_address();
        in->size      = (uint32_t)gp.get_data_length();
        in->direction = gp.is_write() ? BENCH_TLM_DIR_WRITE : BENCH_TLM_DIR_READ;
        if (gp.is_write() && gp.get_data_length() <= sizeof(in->data)) {
            std::memcpy(in->data, gp.get_data_ptr(), gp.get_data_length());
        }

        carrier_handler_(plugin_node_, "tlm-in", &carrier_req_, &carrier_resp_);

        if (gp.is_read() && gp.get_data_length() <= sizeof(out->data)) {
            std::memcpy(gp.get_data_ptr(), out->data, gp.get_data_length());
        }
        gp.set_response_status(
            out->status == (uint32_t)FSS_BASICS_STATUS_OK
                ? tlm::TLM_OK_RESPONSE
                : tlm::TLM_GENERIC_ERROR_RESPONSE);
    }

    void send_lifecycle(const char *qname)
    {
        const fss_layout_t *layout = fss_orch_layout_lifecycle(qname);
        const fss_layout_t *status_layout = fss_orch_layout_status();
        fss_carrier_t req, resp;
        fss_carrier_alloc(&req,  layout);
        fss_carrier_alloc(&resp, status_layout);
        carrier_handler_(plugin_node_, "control", &req, &resp);
        fss_carrier_free(&req);
        fss_carrier_free(&resp);
    }

    void load_plugin(const std::string &path)
    {
        dl_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!dl_) throw std::runtime_error(dlerror());

        auto create =
            (fss_plugin_node_t *(*)(const char *, const fss_bag_t *))
            dlsym(dl_, "fss_plugin_create");
        auto carrier_handler_fn =
            (fss_plugin_carrier_handler_t (*)(fss_plugin_node_t *))
            dlsym(dl_, "fss_plugin_carrier_handler");
        plugin_destroy_ =
            (void (*)(fss_plugin_node_t *)) dlsym(dl_, "fss_plugin_destroy");

        if (!create || !carrier_handler_fn || !plugin_destroy_) {
            throw std::runtime_error("plugin missing required entry points");
        }

        fss_bag_t bootstrap {};
        plugin_node_     = create("fss_sc_wrapped", &bootstrap);
        carrier_handler_ = carrier_handler_fn(plugin_node_);
        fss_bag_clear(&bootstrap);

        const fss_layout_t *layout = fss_plugin_bench_tlm_layout();
        fss_carrier_alloc(&carrier_req_,  layout);
        fss_carrier_alloc(&carrier_resp_, layout);
        std::fprintf(stderr,
            "[fss_sc_wrapper] carrier path enabled "
            "(layout_id=0x%016llx)\n",
            (unsigned long long)layout->id);
    }

    void                        *dl_              = nullptr;
    fss_plugin_node_t           *plugin_node_     = nullptr;
    fss_plugin_carrier_handler_t carrier_handler_ = nullptr;
    void (*plugin_destroy_)(fss_plugin_node_t *)  = nullptr;

    fss_carrier_t carrier_req_  = {};
    fss_carrier_t carrier_resp_ = {};
};
