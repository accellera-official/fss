/*
 * fss_sc_initiator — FSS-binding form of a minimal SystemC TLM initiator.
 *
 * The mirror of fss_sc_spi_memory: that example wraps a TLM *target* socket
 * (an endpoint that RECEIVES carriers); this one wraps a TLM *initiator*
 * socket (an endpoint that SENDS carriers).  The federation author does the
 * same get_endpoint+bind for either — the socket kind decides carrier flow.
 *
 * The model: a top module with one initiator socket and an SC_THREAD that
 * writes 0xDEADBEEF to address 0, reads it back, compares, and prints
 * "FEDERATION PASS" / "FEDERATION FAIL".  When deployed by the artefact
 * wrapper, the wrapper binds the initiator socket to its outbound bridge
 * (initiator_stub): b_transport on this socket becomes a Path-1 TLM carrier
 * delivered to whatever peer the host bound "socket" to (a remote target).
 *
 * The model is socket-only — it carries no knowledge of FSS.  It runs
 * identically whether bound to a local target (plain SystemC) or to a remote
 * target across the federation.
 */
#include "fss/systemc_tlm/artefact.h"
#include "fss/artefact_abi.h"

#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

class fss_initiator_top : public sc_core::sc_module {
public:
    tlm_utils::simple_initiator_socket<fss_initiator_top> socket;

    SC_HAS_PROCESS(fss_initiator_top);

    explicit fss_initiator_top(sc_core::sc_module_name n)
        : sc_core::sc_module(n), socket("socket")
    {
        SC_THREAD(run);
    }

private:
    void run()
    {
        sc_core::sc_time delay = sc_core::SC_ZERO_TIME;

        /* Write 0xDE 0xAD 0xBE 0xEF to address 0. */
        uint8_t                  wdata[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
        tlm::tlm_generic_payload wgp;
        wgp.set_command(tlm::TLM_WRITE_COMMAND);
        wgp.set_address(0);
        wgp.set_data_ptr(wdata);
        wgp.set_data_length(4);
        wgp.set_streaming_width(4);
        wgp.set_byte_enable_ptr(nullptr);
        wgp.set_byte_enable_length(0);
        wgp.set_dmi_allowed(false);
        wgp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
        socket->b_transport(wgp, delay);

        /* Read the four bytes back. */
        uint8_t                  rdata[4] = { 0, 0, 0, 0 };
        tlm::tlm_generic_payload rgp;
        rgp.set_command(tlm::TLM_READ_COMMAND);
        rgp.set_address(0);
        rgp.set_data_ptr(rdata);
        rgp.set_data_length(4);
        rgp.set_streaming_width(4);
        rgp.set_byte_enable_ptr(nullptr);
        rgp.set_byte_enable_length(0);
        rgp.set_dmi_allowed(false);
        rgp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
        socket->b_transport(rgp, delay);

        bool ok = wgp.get_response_status() == tlm::TLM_OK_RESPONSE &&
                  rgp.get_response_status() == tlm::TLM_OK_RESPONSE &&
                  std::memcmp(wdata, rdata, 4) == 0;

        std::printf("[fss_sc_initiator] wrote 0xDEADBEEF to addr 0, read back "
                    "0x%02X%02X%02X%02X\n",
                    rdata[0], rdata[1], rdata[2], rdata[3]);
        std::printf("FEDERATION %s\n", ok ? "PASS" : "FAIL");
        std::fflush(stdout);
    }
};

using artefact_t = fss::systemc_tlm::artefact<fss_initiator_top>;

extern "C" FSS_EXPORT fss_node_t *
fss_create(fss_transport_t * /*transport*/, const char *name)
{
    return reinterpret_cast<fss_node_t *>(new artefact_t(name));
}

extern "C" FSS_EXPORT fss_endpoint_t *
fss_get_endpoint(fss_node_t *handle, const char *endpoint_name)
{
    /* "socket" is the initiator socket directly under top; "fss/sim" is the
     * binding-provided control port.  Both resolve through the wrapper. */
    return reinterpret_cast<artefact_t *>(handle)->get_endpoint(endpoint_name);
}

extern "C" FSS_EXPORT void
fss_destroy(fss_node_t *handle)
{
    delete reinterpret_cast<artefact_t *>(handle);
}
