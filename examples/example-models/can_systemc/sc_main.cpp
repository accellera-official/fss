/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * sc_main.cpp — standalone SystemC harness for the CAN target/initiator.
 *
 * No FSS.  Builds a can_initiator and a can_target, binds the initiator's
 * TLM-2.0 socket to the target's, runs the simulation, and checks the target
 * received exactly what was sent — the SystemC analogue of harness_fmi_can
 * and the Python/Rust self-tests.
 *
 * Exit 0 iff the round-trip matches.
 */
#include "can_initiator.h"
#include "can_target.h"

#include <cstdio>
#include <systemc>

int sc_main(int argc, char **argv)
{
    (void)argc; (void)argv;

    const uint32_t N = 16;

    can_initiator ini("initiator");
    can_target    tgt("target");
    ini.count = N;
    ini.socket.bind(tgt.socket);

    sc_core::sc_start();

    std::printf("sent=%llu received=%llu last_id=0x%X last_byte0=%u\n",
                static_cast<unsigned long long>(ini.tx_count),
                static_cast<unsigned long long>(tgt.rx_count),
                tgt.last_id, tgt.last_byte0);

    bool ok = ini.tx_count == N
           && tgt.rx_count == N
           && tgt.last_id == 0x100u
           && tgt.last_byte0 == static_cast<uint8_t>((N - 1) & 0xFF);

    if (ok) {
        std::printf("[OK] systemc can_target: %u CAN frames received\n", N);
        return 0;
    }
    std::printf("[FAIL] systemc can_target mismatch\n");
    return 1;
}
