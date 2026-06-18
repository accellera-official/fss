/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * simple_initiator_systemc.h — a MINIMAL, FSS-independent SystemC TLM-2.0 initiator.
 *
 * One initiator socket and an SC_THREAD that, when the kernel runs, writes
 * 0xDEADBEEF to `target_address`, reads it back, compares, and prints
 * "FEDERATION PASS" / "FEDERATION FAIL".  It is socket-only — it knows nothing
 * about FSS — so it runs identically whether its socket is bound to a local
 * target (plain SystemC) or, wrapped as an FSS artefact
 * (fss-artefacts/fss_simple_initiator_systemc), to a remote target.
 *
 * `target_address` is a CCI parameter (default 0).  A federation that routes
 * through an address-decoding bridge sets it via a config carrier delivered to
 * the artefact's fss/config port — standard SystemC configuration, no env var.
 *
 * Contrast with spi_initiator_systemc/: that is a heavyweight CCI-parameterised
 * DMI benchmark; this is the smallest possible "drive one write+read" initiator,
 * used as the federation oracle.
 */
#pragma once

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <cci_configuration>

#include <cstdint>

class simple_initiator_systemc : public sc_core::sc_module
{
public:
    tlm_utils::simple_initiator_socket<simple_initiator_systemc> socket;

    explicit simple_initiator_systemc(sc_core::sc_module_name n)
        : sc_core::sc_module(n), socket("socket")
    {
        SC_THREAD(run);
    }

private:
    void run();

    cci::cci_param<uint64_t> target_address{
        "target_address", 0, "Address the initiator writes/reads (default 0)"
    };
};
