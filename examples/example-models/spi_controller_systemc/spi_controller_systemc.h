/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* spi_controller_systemc.h — SPI-like bridge: routes by address to registers or downstream memory. */

#pragma once

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>
#include <cci_configuration>

#include <cstdint>
#include <array>

class spi_controller_systemc : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<spi_controller_systemc>    target_socket;
    tlm_utils::simple_initiator_socket<spi_controller_systemc> initiator_socket;

    explicit spi_controller_systemc(sc_core::sc_module_name n);

    /* Mirror of initiator's address-space constant. */
    static constexpr uint64_t REGISTER_REGION_SIZE = 0x1000;

private:
    void         b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &t);
    bool         get_direct_mem_ptr(tlm::tlm_generic_payload &gp, tlm::tlm_dmi &dmi);
    unsigned int transport_dbg(tlm::tlm_generic_payload &gp);

    /* Callback for the initiator socket — rebase before forwarding upstream. */
    void invalidate_direct_mem_ptr(sc_dt::uint64 start, sc_dt::uint64 end);

    /* CCI parameters — defaults match the spi_initiator_systemc defaults. */
    cci::cci_param<uint64_t> register_base{
        "register_base", 0x0, "Base address of the register region"
    };
    cci::cci_param<uint64_t> memory_base{
        "memory_base", 0x1000, "Base address of the memory region (system view)"
    };
    cci::cci_param<uint64_t> memory_size{
        "memory_size", 0x1000, "Size of the memory region in bytes"
    };
    cci::cci_param<uint64_t> naughty_address{
        "naughty_address", 0xF00,
        "Register offset (within the register region) that triggers a naughty wait inside b_transport"
    };
    cci::cci_param<sc_core::sc_time> naughty_wait{
        "naughty_wait", sc_core::sc_time(1, sc_core::SC_NS),
        "Duration of the naughty wait that the controller calls inside b_transport"
    };

    /* Internal register store — addressed in controller's local register space. */
    std::array<uint8_t, REGISTER_REGION_SIZE> reg_store_{};
};
