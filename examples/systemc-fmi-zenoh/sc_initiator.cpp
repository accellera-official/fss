/*
 * sc_initiator.cpp — process A of the SystemC↔Zenoh↔FMI demo.
 *
 * Spawns the FMI host as a child process, then runs a SystemC
 * simulation whose TLM-2.0 b_transport calls go over Zenoh to the
 * host, which forwards them through FMI 3.0 Set/GetBinary to the
 * plugin.
 *
 *   ./fss_systemc_fmi_zenoh <host_bin> <fmu.dylib> <plugin.dylib>
 */

#include "fss_sc_zenoh_wrapper.h"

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

static pid_t
spawn_host(const char *host_bin, const char *fmu_path, const char *plugin_path)
{
    pid_t pid = fork();
    if (pid != 0) return pid;
    execl(host_bin, host_bin, fmu_path, plugin_path, (char *)NULL);
    perror("execl");
    _exit(1);
}

static void
send_finalise(fss_pp_session_t *s, const std::string &control_key)
{
    const fss_layout_t *layout = fss_orch_layout_finalise();
    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);
    fss_pp_query_carrier(s, control_key.c_str(), &req, layout, &resp, 1000);
    fss_carrier_free(&req);
    fss_carrier_free(&resp);
}

int
sc_main(int argc, char *argv[])
{
    if (argc != 4) {
        std::fprintf(stderr,
            "usage: %s <host_bin> <fmu.dylib> <plugin.dylib>\n", argv[0]);
        return 2;
    }

    /* Fork-exec the FMI host process FIRST so its Zenoh listener is
     * up before we try to connect. */
    pid_t host_pid = spawn_host(argv[1], argv[2], argv[3]);
    if (host_pid < 0) { std::perror("fork"); return 1; }
    std::fprintf(stderr, "[sc-init] spawned fmi_host pid=%d\n", host_pid);

    /* Give Zenoh listener time to bind. */
    sleep(2);

    fss_sc_zenoh_wrapper memory("memory_via_zenoh", "fmu_host");
    tiny_initiator       cpu("cpu");
    cpu.socket.bind(memory.target_socket);

    sc_core::sc_start();

    /* Tell the host to exit cleanly. */
    send_finalise(memory.session(), memory.control_key());
    waitpid(host_pid, nullptr, 0);
    std::fprintf(stderr, "[sc-init] host reaped, exiting\n");

    return 0;
}
