/*
 * fss_sc_zenoh_wrapper.h — SystemC sc_module that exposes a TLM-2.0
 *                          target socket and forwards transactions
 *                          over Zenoh as FSS bags.
 *
 *      sc_main initiator (process A)
 *          │
 *          ▼  TLM-2.0 b_transport
 *      fss_sc_zenoh_wrapper           (this class)
 *          │
 *          ▼  fss_pp_query — CBOR-encoded bag → Zenoh
 *  ╔═════════ network / IPC ══════════╗
 *          │
 *          ▼  Zenoh queryable
 *      fmi_host (process B)
 *          │
 *          ▼  fmi3SetBinary / fmi3GetBinary
 *      FMU shell  →  FSS plugin
 *
 * Unlike fss_sc_fmi_wrapper, this version does NOT skip the bag
 * mechanism on the hot path — every TLM transaction round-trips
 * through Zenoh.  Performance is correspondingly limited by Zenoh
 * RPC latency (~100 µs in our measurements).
 *
 * The fast-path probe is deliberately NOT used here: pointer
 * passing only works in-process, and the whole point of this
 * example is to demonstrate the cross-process Zenoh path.
 */

#pragma once

#include "../tlm-pingpong/zenoh_helpers.h"

#include <fss/bag.h>
#include <fss/basics.h>
#include <fss/tlm-fields.h>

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

        tlm_in_key_   = "fss/" + peer_name_ + "/tlm-in";
        control_key_  = "fss/" + peer_name_ + "/control";
        std::fprintf(stderr,
            "[fss_sc_zenoh_wrapper] connected, target keyexpr=%s\n",
            tlm_in_key_.c_str());
    }

    ~fss_sc_zenoh_wrapper() override
    {
        if (session_) fss_pp_close(session_);
    }

    fss_pp_session_t  *session()        { return session_; }
    const std::string &control_key() const { return control_key_; }

private:
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &)
    {
        fss_bag_t req {};
        fss_bag_t resp{};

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

        int rc = fss_pp_query(session_, tlm_in_key_.c_str(),
                              &req, &resp, /*timeout_ms=*/5000);
        if (rc != 0) {
            gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
            fss_bag_clear(&req); fss_bag_clear(&resp);
            return;
        }

        fss_basics_status_t st = FSS_BASICS_STATUS_OTHER;
        fss_bag_get_basics_status(&resp, &st);
        if (gp.is_read()) {
            const uint8_t *d = nullptr; size_t dl = 0;
            if (fss_bag_get_tlm_payload(&resp, &d, &dl) && d) {
                std::memcpy(gp.get_data_ptr(), d,
                            std::min(dl, (size_t)gp.get_data_length()));
            }
        }
        gp.set_response_status(st == FSS_BASICS_STATUS_OK
            ? tlm::TLM_OK_RESPONSE
            : tlm::TLM_GENERIC_ERROR_RESPONSE);

        fss_bag_clear(&req); fss_bag_clear(&resp);
    }

    fss_pp_session_t *session_ = nullptr;
    std::string       peer_name_;
    std::string       tlm_in_key_;
    std::string       control_key_;
};
