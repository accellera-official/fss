/*
 * bench_systemc_fmi_zenoh.cpp — TLM-rate measurement across the
 *                               cross-process SystemC↔Zenoh↔FMI path.
 *
 * Spawns the existing fss_fmi_zenoh_host as a child process, opens
 * a Zenoh-backed SystemC wrapper, runs N TLM transactions through
 * the chain.  Measures per-call round-trip time.
 *
 * Expectation: dominated by Zenoh local-loopback latency (~100 µs).
 */

#include "bench_common.h"
#include "../examples/systemc-fmi-zenoh/fss_sc_zenoh_wrapper.h"

#include <fss/carrier.h>
#include <fss/layout.h>
#include <fss/orch_layouts.h>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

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
        for (uint64_t i = 0; i < 100; i++) {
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
        report("SystemC ↔ Zenoh ↔ FMI", N, now_ns() - start);
    }

private:
    uint64_t N;
};

static pid_t
spawn_host(const char *host_bin, const char *fmu_path, const char *plugin_path)
{
    pid_t pid = fork();
    if (pid != 0) return pid;
    execl(host_bin, host_bin, fmu_path, plugin_path, (char *)NULL);
    perror("execl");
    _exit(1);
}

int sc_main(int argc, char *argv[])
{
    if (argc != 4) {
        std::fprintf(stderr,
            "usage: %s <host_bin> <fmu.dylib> <plugin.dylib>\n", argv[0]);
        return 2;
    }

    pid_t host_pid = spawn_host(argv[1], argv[2], argv[3]);
    if (host_pid < 0) { std::perror("fork"); return 1; }
    sleep(2);   /* give the host time to bind its Zenoh listener */

    fss_sc_zenoh_wrapper memory("memory", "fmu_host");
    bench_initiator      cpu("cpu", /*iters=*/ 5000);
    cpu.socket.bind(memory.target_socket);

    sc_core::sc_start();

    /* Tell host to exit cleanly. */
    const fss_layout_t *fin_layout = fss_orch_layout_finalise();
    fss_carrier_t fin_req, fin_resp;
    fss_carrier_alloc(&fin_req,  fin_layout);
    fss_carrier_alloc(&fin_resp, fin_layout);
    fss_pp_query_carrier(memory.session(), memory.control_key().c_str(),
                         &fin_req, fin_layout, &fin_resp, 1000);
    fss_carrier_free(&fin_req);
    fss_carrier_free(&fin_resp);
    waitpid(host_pid, nullptr, 0);
    return 0;
}
