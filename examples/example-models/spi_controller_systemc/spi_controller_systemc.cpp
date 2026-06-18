/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* spi_controller_systemc.cpp — SPI bridge: routes by address to internal registers or downstream memory. */

#include "spi_controller_systemc.h"

#include <cstring>

spi_controller_systemc::spi_controller_systemc(sc_core::sc_module_name n)
    : sc_core::sc_module(n)
    , target_socket("target_socket")
    , initiator_socket("initiator_socket")
{
    target_socket.register_b_transport(this, &spi_controller_systemc::b_transport);
    target_socket.register_get_direct_mem_ptr(this, &spi_controller_systemc::get_direct_mem_ptr);
    target_socket.register_transport_dbg(this, &spi_controller_systemc::transport_dbg);

    initiator_socket.register_invalidate_direct_mem_ptr(
        this, &spi_controller_systemc::invalidate_direct_mem_ptr);

    reg_store_.fill(0);
}

void spi_controller_systemc::b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &t)
{
    const uint64_t addr = gp.get_address();
    const uint32_t len  = gp.get_data_length();
    const auto     cmd  = gp.get_command();

    /* Synthetic SPI clock delay — advanced in t so the initiator accounts for it
     * without a wait() here (correct TLM loose-timing pattern; see judgement note). */
    t += sc_core::sc_time(20, sc_core::SC_NS);

    /* --- Register region ------------------------------------------------- */
    const uint64_t reg_lo = register_base.get_value();
    const uint64_t reg_hi = reg_lo + REGISTER_REGION_SIZE;
    if (addr >= reg_lo && addr < reg_hi) {
        const uint64_t local = addr - reg_lo;
        if (local + len > REGISTER_REGION_SIZE) {
            gp.set_response_status(tlm::TLM_BURST_ERROR_RESPONSE);
            return;
        }
        if (cmd == tlm::TLM_WRITE_COMMAND)
            std::memcpy(reg_store_.data() + local, gp.get_data_ptr(), len);
        else
            std::memcpy(gp.get_data_ptr(), reg_store_.data() + local, len);
        gp.set_response_status(tlm::TLM_OK_RESPONSE);

        /* DELIBERATE spec violation for testing: 02-mutability.md says a handler
         * MUST NOT advance time during a synchronous carrier delivery.  This
         * register exists to exercise that case so wrappers can be tested
         * against it.  Real targets MUST NOT do this. */
        if (local == naughty_address.get_value())
            sc_core::wait(naughty_wait.get_value());

        return;
    }

    /* --- Memory region — rebase and forward ------------------------------ */
    const uint64_t mem_lo = memory_base.get_value();
    const uint64_t mem_hi = mem_lo + memory_size.get_value();
    if (addr >= mem_lo && addr < mem_hi) {
        gp.set_address(addr - mem_lo);
        initiator_socket->b_transport(gp, t);
        gp.set_address(addr);
        return;
    }

    gp.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
}

bool spi_controller_systemc::get_direct_mem_ptr(tlm::tlm_generic_payload &gp, tlm::tlm_dmi &dmi)
{
    const uint64_t addr   = gp.get_address();
    const uint64_t mem_lo = memory_base.get_value();
    const uint64_t mem_hi = mem_lo + memory_size.get_value();

    if (addr < mem_lo || addr >= mem_hi)
        return false;   /* Registers do not support DMI. */

    gp.set_address(addr - mem_lo);
    const bool granted = initiator_socket->get_direct_mem_ptr(gp, dmi);
    gp.set_address(addr);

    if (!granted)
        return false;

    /* Rebase DMI region to the initiator's (system) view. */
    dmi.set_start_address(dmi.get_start_address() + mem_lo);
    dmi.set_end_address(dmi.get_end_address()   + mem_lo);
    return true;
}

unsigned int spi_controller_systemc::transport_dbg(tlm::tlm_generic_payload &gp)
{
    const uint64_t addr = gp.get_address();
    const uint32_t len  = gp.get_data_length();
    const auto     cmd  = gp.get_command();

    /* --- Register region ------------------------------------------------- */
    const uint64_t reg_lo = register_base.get_value();
    const uint64_t reg_hi = reg_lo + REGISTER_REGION_SIZE;
    if (addr >= reg_lo && addr < reg_hi) {
        const uint64_t local = addr - reg_lo;
        if (local + len > REGISTER_REGION_SIZE)
            return 0;
        if (cmd == tlm::TLM_WRITE_COMMAND)
            std::memcpy(reg_store_.data() + local, gp.get_data_ptr(), len);
        else
            std::memcpy(gp.get_data_ptr(), reg_store_.data() + local, len);
        gp.set_response_status(tlm::TLM_OK_RESPONSE);
        return len;
    }

    /* --- Memory region — rebase and forward ------------------------------ */
    const uint64_t mem_lo = memory_base.get_value();
    const uint64_t mem_hi = mem_lo + memory_size.get_value();
    if (addr >= mem_lo && addr < mem_hi) {
        gp.set_address(addr - mem_lo);
        const unsigned int n = initiator_socket->transport_dbg(gp);
        gp.set_address(addr);
        return n;
    }

    return 0;
}

void spi_controller_systemc::invalidate_direct_mem_ptr(sc_dt::uint64 start, sc_dt::uint64 end)
{
    const uint64_t mem_lo = memory_base.get_value();
    target_socket->invalidate_direct_mem_ptr(start + mem_lo, end + mem_lo);
}
