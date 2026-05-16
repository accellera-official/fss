/*
 * testbench.cpp — tiny SystemC testbench using fss_sc_wrapper to host
 * the in-proc-plugin mem_plugin.dylib.
 *
 * Invocation:
 *   fss_sc_testbench /path/to/mem_plugin.dylib
 */

#include "fss_sc_wrapper.h"

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

#include <cstdio>
#include <cstring>

class tiny_initiator : public sc_core::sc_module
{
public:
    tlm_utils::simple_initiator_socket<tiny_initiator> socket;

    SC_HAS_PROCESS(tiny_initiator);
    tiny_initiator(sc_core::sc_module_name n)
        : sc_core::sc_module(n), socket("socket")
    {
        SC_THREAD(run);
    }

    void run()
    {
        sc_core::sc_time delay = sc_core::SC_ZERO_TIME;

        // 4 single-byte writes
        for (int i = 0; i < 4; i++) {
            uint8_t data = 0xa0 + i;
            tlm::tlm_generic_payload gp;
            gp.set_command(tlm::TLM_WRITE_COMMAND);
            gp.set_address(0x1000 + i);
            gp.set_data_ptr(&data);
            gp.set_data_length(1);
            gp.set_streaming_width(1);
            gp.set_byte_enable_ptr(nullptr);
            gp.set_dmi_allowed(false);
            gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
            socket->b_transport(gp, delay);
            std::printf("[sc-cpu] write @0x%llx = 0x%02x → %s\n",
                (unsigned long long)gp.get_address(), data,
                gp.get_response_status() == tlm::TLM_OK_RESPONSE ? "ok" : "err");
        }

        // 4 single-byte reads
        for (int i = 0; i < 4; i++) {
            uint8_t data = 0;
            tlm::tlm_generic_payload gp;
            gp.set_command(tlm::TLM_READ_COMMAND);
            gp.set_address(0x1000 + i);
            gp.set_data_ptr(&data);
            gp.set_data_length(1);
            gp.set_streaming_width(1);
            gp.set_byte_enable_ptr(nullptr);
            gp.set_dmi_allowed(false);
            gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
            socket->b_transport(gp, delay);
            std::printf("[sc-cpu] read  @0x%llx       → %s, value=0x%02x\n",
                (unsigned long long)gp.get_address(),
                gp.get_response_status() == tlm::TLM_OK_RESPONSE ? "ok" : "err",
                data);
        }
    }
};

int sc_main(int argc, char *argv[])
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <path-to-mem_plugin.dylib>\n", argv[0]);
        return 2;
    }

    fss_sc_wrapper memory("memory_wrapper", argv[1]);
    tiny_initiator cpu("cpu");
    cpu.socket.bind(memory.target_socket);

    sc_core::sc_start();
    return 0;
}
