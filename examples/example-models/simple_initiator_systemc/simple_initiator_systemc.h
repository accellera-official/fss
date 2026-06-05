/*
 * simple_initiator_systemc.h — a MINIMAL, FSS-independent SystemC TLM-2.0 initiator.
 *
 * One initiator socket and an SC_THREAD that, when the kernel runs, writes
 * 0xDEADBEEF to address 0 over b_transport, reads it back, compares, and prints
 * "FEDERATION PASS" / "FEDERATION FAIL".  It is socket-only — it knows nothing
 * about FSS — so it runs identically whether its socket is bound to a local
 * target (plain SystemC) or, when wrapped as an FSS artefact
 * (fss-artefacts/fss_simple_initiator_systemc), to a remote target across a federation.
 *
 * Contrast with spi_initiator_systemc/: that is a heavyweight CCI-parameterised
 * DMI benchmark; this is the smallest possible "drive one write+read" initiator,
 * used as the federation oracle.
 */
#pragma once

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>

class simple_initiator_systemc : public sc_core::sc_module
{
public:
    tlm_utils::simple_initiator_socket<simple_initiator_systemc> socket;

    SC_HAS_PROCESS(simple_initiator_systemc);

    explicit simple_initiator_systemc(sc_core::sc_module_name n)
        : sc_core::sc_module(n), socket("socket")
    {
        SC_THREAD(run);
    }

private:
    void run();
};
