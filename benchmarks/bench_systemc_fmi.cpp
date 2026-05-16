/*
 * bench_systemc_fmi.cpp — TLM-2.0 → FMI 3.0 → FSS plugin, end-to-end.
 *
 * Same workload as bench_systemc, but the wrapped target is an FMU
 * (fss_mem_fmu.dylib) which itself wraps a plugin (mem_plugin.dylib).
 * Demonstrates that SystemC initiators can talk to FMI 3.0 FMUs
 * via FSS, with the fast-path probe collapsing the chain to a
 * direct fnptr call when both ends support it.
 */

#include "bench_common.h"
#include "../examples/systemc-fmi/fss_sc_fmi_wrapper.h"

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

class bench_initiator : public sc_core::sc_module
{
public:
    tlm_utils::simple_initiator_socket<bench_initiator> socket;

    SC_HAS_PROCESS(bench_initiator);
    bench_initiator(sc_core::sc_module_name n, uint64_t iterations)
        : sc_core::sc_module(n), socket("socket"), N(iterations)
    {
        SC_THREAD(run);
    }

    void run()
    {
        sc_core::sc_time delay = sc_core::SC_ZERO_TIME;
        uint8_t data = 0xa5;

        /* Warm */
        for (uint64_t i = 0; i < 1000; i++) {
            tlm::tlm_generic_payload gp;
            gp.set_command(tlm::TLM_WRITE_COMMAND);
            gp.set_address(i & 0x3fff);
            gp.set_data_ptr(&data);
            gp.set_data_length(1);
            gp.set_streaming_width(1);
            gp.set_byte_enable_ptr(nullptr);
            gp.set_dmi_allowed(false);
            gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
            socket->b_transport(gp, delay);
        }

        uint64_t start = now_ns();
        for (uint64_t i = 0; i < N; i++) {
            tlm::tlm_generic_payload gp;
            gp.set_command(tlm::TLM_WRITE_COMMAND);
            gp.set_address(i & 0x3fff);
            gp.set_data_ptr(&data);
            gp.set_data_length(1);
            gp.set_streaming_width(1);
            gp.set_byte_enable_ptr(nullptr);
            gp.set_dmi_allowed(false);
            gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
            socket->b_transport(gp, delay);
        }
        report("SystemC → FMI → FSS plugin", N, now_ns() - start);
    }

private:
    uint64_t N;
};

int sc_main(int argc, char *argv[])
{
    if (argc != 3) {
        std::fprintf(stderr,
            "usage: %s <fmu.dylib> <plugin.dylib>\n", argv[0]);
        return 2;
    }
    setenv("FSS_PLUGIN_PATH", argv[2], 1);

    fss_sc_fmi_wrapper memory("mem", argv[1]);
    bench_initiator    cpu("cpu", 200000);
    cpu.socket.bind(memory.target_socket);
    sc_core::sc_start();
    return 0;
}
