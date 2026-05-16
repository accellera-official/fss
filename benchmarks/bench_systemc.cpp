/*
 * bench_systemc.cpp — TLM via SystemC b_transport into an FSS plugin.
 *
 * Same workload as bench_inproc, plus SystemC TLM-2.0 dispatch and
 * the wrapper's bag construction.  Comparing this with bench_inproc
 * isolates the SystemC dispatch overhead.
 */

#include "bench_common.h"
#include "../examples/qbox-systemc/fss_sc_wrapper.h"

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

#include <cstdio>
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
        uint64_t elapsed = now_ns() - start;
        report("SystemC + FSS wrapper", N, elapsed);
    }

private:
    uint64_t N;
};

int sc_main(int argc, char *argv[])
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <mem_plugin.dylib>\n", argv[0]);
        return 2;
    }
    fss_sc_wrapper memory("memory_wrapper", argv[1]);
    bench_initiator cpu("cpu", 200000);
    cpu.socket.bind(memory.target_socket);
    sc_core::sc_start();
    return 0;
}
