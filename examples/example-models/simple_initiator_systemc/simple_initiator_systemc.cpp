/* simple_initiator_systemc.cpp — the write/read/compare process (see header). */

#include "simple_initiator_systemc.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

/* Target address: configurable so the same initiator can drive a target mapped
 * at any address.  Default 0 (a target whose memory starts at 0, e.g. a direct
 * spi_memory).  A federation that routes through an address-decoding bridge
 * (spi_controller maps its downstream memory at 0x1000) sets FSS_TARGET_ADDR so
 * the transaction reaches the memory rather than the bridge's own registers.
 * Reading config from the environment keeps the model FSS-independent. */
static uint64_t target_address()
{
    const char *e = std::getenv("FSS_TARGET_ADDR");
    return e ? (uint64_t)std::strtoull(e, nullptr, 0) : 0;
}

void simple_initiator_systemc::run()
{
    sc_core::sc_time delay = sc_core::SC_ZERO_TIME;
    const uint64_t   addr  = target_address();

    /* Write 0xDE 0xAD 0xBE 0xEF to the target address. */
    uint8_t                  wdata[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    tlm::tlm_generic_payload wgp;
    wgp.set_command(tlm::TLM_WRITE_COMMAND);
    wgp.set_address(addr);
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
    rgp.set_address(addr);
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

    std::printf("[simple_initiator_systemc] wrote 0xDEADBEEF to addr 0x%llX, read back "
                "0x%02X%02X%02X%02X\n",
                (unsigned long long)addr, rdata[0], rdata[1], rdata[2], rdata[3]);
    std::printf("FEDERATION %s\n", ok ? "PASS" : "FAIL");
    std::fflush(stdout);
}
