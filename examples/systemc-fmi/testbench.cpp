/*
 * testbench.cpp — SystemC initiator driving an FMI 3.0 FMU,
 *                  via FSS as the connection abstraction.
 *
 * Usage:  fss_systemc_fmi <fmu.dylib> <plugin.dylib>
 *
 * The FMU is the existing fss_mem_fmu.dylib; the plugin it loads
 * (FSS_PLUGIN_PATH env var) is the existing mem_plugin.dylib.
 * fss_sc_fmi_wrapper bridges TLM-2.0 to FMI 3.0; if the plugin
 * supports the in-proc fast path, the wrapper installs a direct
 * handler and skips FMI on the hot path.
 */

#include "fss_sc_fmi_wrapper.h"

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

#include <cstdio>
#include <cstdlib>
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
    if (argc != 3) {
        std::fprintf(stderr,
            "usage: %s <fmu.dylib> <plugin.dylib>\n", argv[0]);
        return 2;
    }

    /* Tell the FMU which plugin to load (via its env-var bootstrap). */
    setenv("FSS_PLUGIN_PATH", argv[2], 1);

    fss_sc_fmi_wrapper memory_via_fmi("memory_via_fmi", argv[1]);
    tiny_initiator     cpu("cpu");
    cpu.socket.bind(memory_via_fmi.target_socket);

    sc_core::sc_start();
    return 0;
}
