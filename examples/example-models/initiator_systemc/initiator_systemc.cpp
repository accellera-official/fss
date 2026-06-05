/* initiator_systemc.cpp — the write/read/compare process (see header). */

#include "initiator_systemc.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

void initiator_systemc::run()
{
    sc_core::sc_time delay = sc_core::SC_ZERO_TIME;

    /* Write 0xDE 0xAD 0xBE 0xEF to address 0. */
    uint8_t                  wdata[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    tlm::tlm_generic_payload wgp;
    wgp.set_command(tlm::TLM_WRITE_COMMAND);
    wgp.set_address(0);
    wgp.set_data_ptr(wdata);
    wgp.set_data_length(4);
    wgp.set_streaming_width(4);
    wgp.set_byte_enable_ptr(nullptr);
    wgp.set_byte_enable_length(0);
    wgp.set_dmi_allowed(false);
    wgp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
    socket->b_transport(wgp, delay);

    /* Read the four bytes back. */
    uint8_t                  rdata[4] = { 0, 0, 0, 0 };
    tlm::tlm_generic_payload rgp;
    rgp.set_command(tlm::TLM_READ_COMMAND);
    rgp.set_address(0);
    rgp.set_data_ptr(rdata);
    rgp.set_data_length(4);
    rgp.set_streaming_width(4);
    rgp.set_byte_enable_ptr(nullptr);
    rgp.set_byte_enable_length(0);
    rgp.set_dmi_allowed(false);
    rgp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
    socket->b_transport(rgp, delay);

    bool ok = wgp.get_response_status() == tlm::TLM_OK_RESPONSE &&
              rgp.get_response_status() == tlm::TLM_OK_RESPONSE &&
              std::memcmp(wdata, rdata, 4) == 0;

    std::printf("[initiator_systemc] wrote 0xDEADBEEF to addr 0, read back "
                "0x%02X%02X%02X%02X\n",
                rdata[0], rdata[1], rdata[2], rdata[3]);
    std::printf("FEDERATION %s\n", ok ? "PASS" : "FAIL");
    std::fflush(stdout);
}
