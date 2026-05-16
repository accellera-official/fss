/*
 * bench_tlm_native.cpp — TLM-2.0 with FSS only as orchestrator,
 *                        not in the data path.
 *
 * Two SystemC modules in the same process:
 *
 *   bench_init ───[SystemC tlm_initiator_socket]───> bench_target
 *
 * connected via direct TLM-2.0 socket binding.  FSS does the
 * orchestration (probes the target for its socket pointer via a
 * carrier, then binds during elaboration).  After binding,
 * b_transport is native SystemC — the FSS layer is not in the
 * data path at all.
 *
 * Compares two configurations:
 *
 *   A) Native bind (no FSS) — pure SystemC speed-of-light
 *   B) FSS-orchestrated bind — FSS carrier negotiates the connection,
 *      result is the same direct binding
 */

#include "bench_common.h"

#include <fss/carrier.h>
#include <fss/intern.h>
#include <fss/layout.h>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#define MEM_BYTES 0x10000
#define BENCH_N   200000

/* Layout for the socket-probe carrier: one raw 8-byte field carrying
 * the socket pointer.  The layout id IS the probe identity. */
static const fss_layout_t *
socket_probe_layout(void)
{
    static const fss_layout_t *cached = NULL;
    if (cached) return cached;
    fss_layout_builder_t *b = fss_layout_builder_create();
    fss_layout_builder_add_mutable(b,
        fss_intern("fss-community:fast-path/tlm-2.0-target-socket-handle"),
        "0.1.0", "raw", sizeof(uintptr_t));
    cached = fss_layout_builder_build(b);
    return cached;
}

/* ---------------------------------------------------------------------- */

class bench_target : public sc_core::sc_module
{
public:
    tlm_utils::simple_target_socket<bench_target> socket;

    SC_HAS_PROCESS(bench_target);
    bench_target(sc_core::sc_module_name n)
        : sc_core::sc_module(n), socket("socket")
    {
        socket.register_b_transport(this, &bench_target::b_transport);
    }

    /* FSS orchestration handler: return our socket address in a carrier. */
    int on_fss(const fss_carrier_t *req, fss_carrier_t *resp)
    {
        const fss_layout_t *layout = socket_probe_layout();
        if (req->id != layout->id) return -1;
        uintptr_t addr = (uintptr_t)&socket;
        std::memcpy(resp->data_ptr, &addr, sizeof addr);
        return 0;
    }

private:
    void b_transport(tlm::tlm_generic_payload &gp, sc_core::sc_time &)
    {
        if (gp.get_address() + gp.get_data_length() > MEM_BYTES) {
            gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
            return;
        }
        if (gp.is_write()) {
            std::memcpy(bytes_ + gp.get_address(),
                        gp.get_data_ptr(), gp.get_data_length());
        } else {
            std::memcpy(gp.get_data_ptr(),
                        bytes_ + gp.get_address(), gp.get_data_length());
        }
        gp.set_response_status(tlm::TLM_OK_RESPONSE);
    }

    uint8_t bytes_[MEM_BYTES] = {0};
};

/* ---------------------------------------------------------------------- */

class bench_init : public sc_core::sc_module
{
public:
    tlm_utils::simple_initiator_socket<bench_init> socket;
    const char *label;

    SC_HAS_PROCESS(bench_init);
    bench_init(sc_core::sc_module_name n, const char *label_)
        : sc_core::sc_module(n), socket("socket"), label(label_)
    {
        SC_THREAD(run);
    }

private:
    void run()
    {
        sc_core::sc_time delay = sc_core::SC_ZERO_TIME;
        uint8_t data = 0xa5;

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
        for (uint64_t i = 0; i < BENCH_N; i++) {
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
        report(label, BENCH_N, elapsed);
    }
};

/* ---------------------------------------------------------------------- */
/*  FSS-orchestrated binding helper                                        */
/* ---------------------------------------------------------------------- */

static bool
fss_orchestrate_bind(bench_init &init, bench_target &target)
{
    const fss_layout_t *layout = socket_probe_layout();
    fss_carrier_t req, resp;
    fss_carrier_alloc(&req,  layout);
    fss_carrier_alloc(&resp, layout);

    if (target.on_fss(&req, &resp) != 0) {
        std::fprintf(stderr, "[fss-orch] target rejected probe\n");
        fss_carrier_free(&req);
        fss_carrier_free(&resp);
        return false;
    }

    uintptr_t addr;
    std::memcpy(&addr, resp.data_ptr, sizeof addr);
    auto *peer_socket =
        reinterpret_cast<tlm_utils::simple_target_socket<bench_target> *>(addr);

    init.socket.bind(*peer_socket);
    std::fprintf(stderr,
        "[fss-orch] bound init.socket → target.socket "
        "(socket addr=%p)\n", (void *)addr);

    fss_carrier_free(&req);
    fss_carrier_free(&resp);
    return true;
}

/* ---------------------------------------------------------------------- */

int sc_main(int argc, char *argv[])
{
    bool fss_mode = (argc > 1 && std::strcmp(argv[1], "fss") == 0);

    bench_target mem("mem");
    bench_init   cpu("cpu",
        fss_mode ? "TLM-2.0 (FSS-orchestrated)"
                 : "TLM-2.0 (native bind)");

    if (fss_mode) {
        if (!fss_orchestrate_bind(cpu, mem)) return 1;
    } else {
        cpu.socket.bind(mem.socket);
    }

    sc_core::sc_start();
    return 0;
}
