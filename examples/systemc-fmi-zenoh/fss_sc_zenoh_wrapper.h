/*
 * fss_sc_zenoh_wrapper.h — SystemC sc_module that exposes a TLM-2.0
 *                          target socket and forwards transactions
 *                          over Zenoh as carrier wire form.
 *
 *      sc_main initiator (process A)
 *          │
 *          ▼  TLM-2.0 b_transport
 *      fss_sc_zenoh_wrapper           (this class)
 *          │
 *          ▼  fss_pp_query_carrier — carrier wire bytes → Zenoh
 *  ╔═════════ network / IPC ══════════╗
 *          │
 *          ▼  Zenoh queryable (carrier handler)
 *      fmi_host (process B)
 *          │
 *          ▼  fmi3SetBinary / fmi3GetBinary (carrier wire form)
 *      FMU shell  →  FSS plugin
 *
 * All paths use the carrier mechanism (Phase C).
 */

#pragma once

#include "../tlm-pingpong/zenoh_helpers.h"
#include "../in-proc-plugin/include/fss_plugin.h"

#include <fss/basics.h>
#include <fss/carrier.h>
#include <fss/layout.h>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

class fss_sc_zenoh_wrapper : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<fss_sc_zenoh_wrapper> target_socket;

    SC_HAS_PROCESS(fss_sc_zenoh_wrapper);

    fss_sc_zenoh_wrapper(sc_core::sc_module_name n,
                         const std::string &peer_name,
                         const std::string &endpoint = "tcp/127.0.0.1:17449")
        : sc_core::sc_module(n)
        , target_socket("target_socket")
        , peer_name_(peer_name)
    {
        target_socket.register_b_transport(this,
            &fss_sc_zenoh_wrapper::b_transport);

        session_ = fss_pp_open("sc_initiator", "connect", endpoint.c_str());
        if (!session_) {
            throw std::runtime_error("zenoh open (connect) failed — "
                "is the FMI host process listening?");
        }

        layout_      = fss_plugin_bench_tlm_layout();
        tlm_in_key_  = "fss/" + peer_name_ + "/tlm-in";
        control_key_ = "fss/" + peer_name_ + "/control";

        fss_carrier_alloc(&req_,  layout_);
        fss_carrier_alloc(&resp_, layout_);

        std::fprintf(stderr,
            "[fss_sc_zenoh_wrapper] connected, target keyexpr=%s\n",
            tlm_in_key_.c_str());
    }

    ~fss_sc_zenoh_wrapper() override
    {
        fss_carrier_free(&req_);
        fss_carrier_free(&resp_);
        if (session_) fss_pp_close(session_);
    }

    fss_pp_session_t  *session()        { return session_; }
    const std::string &control_key() const { return control_key_; }

private:
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &)
    {
        bench_tlm_payload_t *p = (bench_tlm_payload_t *)req_.data_ptr;
        p->address   = (uint64_t)gp.get_address();
        p->size      = (uint32_t)gp.get_data_length();
        p->direction = gp.is_write() ? BENCH_TLM_DIR_WRITE : BENCH_TLM_DIR_READ;
        if (gp.is_write() && gp.get_data_length() <= sizeof(p->data)) {
            std::memcpy(p->data, gp.get_data_ptr(), gp.get_data_length());
        }

        int rc = fss_pp_query_carrier(session_, tlm_in_key_.c_str(),
                                      &req_, layout_, &resp_, 5000);
        if (rc != 0) {
            gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
            return;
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

    fss_pp_session_t   *session_     = nullptr;
    const fss_layout_t *layout_      = nullptr;
    fss_carrier_t       req_         = {};
    fss_carrier_t       resp_        = {};
    std::string         peer_name_;
    std::string         tlm_in_key_;
    std::string         control_key_;
};
