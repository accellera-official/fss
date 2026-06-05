/* spi_initiator_systemc.h — TLM-2.0 initiator: CCI-parameterised address-space benchmark. */

#pragma once

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <cci_configuration>

#include <cstdint>

class spi_initiator_systemc : public sc_core::sc_module
{
public:
    tlm_utils::simple_initiator_socket<spi_initiator_systemc> socket;

    SC_HAS_PROCESS(spi_initiator_systemc);

    explicit spi_initiator_systemc(sc_core::sc_module_name n)
        : sc_core::sc_module(n), socket("socket")
    {
        SC_THREAD(run);
    }

    /* Address-space constants (visible to test benches). */
    static constexpr uint64_t REGISTER_REGION_SIZE = 0x1000;   /* 4 KiB */
    static constexpr uint64_t MEMORY_REGION_SIZE   = 0x1000;   /* 4 KiB */

    /* Override ops-per-phase before elaboration (e.g. an FSS federation runs a
     * handful of ops, not the 1,000,000 benchmark default). */
    void set_n_ops(uint64_t v) { n_ops = v; }

private:
    void run();

    cci::cci_param<uint64_t> n_ops{
        "n_ops", 1000000, "Number of ops per benchmark phase"
    };
    cci::cci_param<uint64_t> register_base{
        "register_base", 0x0, "Base address of the SPI controller register region"
    };
    cci::cci_param<uint64_t> memory_base{
        "memory_base", 0x1000, "Base address of the SPI controller memory region"
    };
    cci::cci_param<uint64_t> naughty_offset{
        "naughty_offset", 0xF00,
        "Register-region offset of the naughty register on the controller"
    };
};
