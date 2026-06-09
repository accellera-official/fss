/*
 * can_target_fss.h — the clean can_systemc can_target with a teardown report.
 *
 * Wraps examples/example-models/can_systemc/can_target UNCHANGED, adding only a
 * destructor that prints the standard CAN oracle when the artefact's kernel
 * tears down — so the SystemC member of the CAN-target corpus self-reports the
 * same way the Rust/FMI/Python targets do (rx count + last id + last byte0).
 * The wrapped model has no FSS scaffolding; this subclass adds none either,
 * beyond the print.
 */
#ifndef FSS_CAN_TARGET_SYSTEMC_FSS_H
#define FSS_CAN_TARGET_SYSTEMC_FSS_H

#include "can_target.h"

#include <cstdint>
#include <cstdio>
#include <systemc>

struct can_target_fss : can_target {
    explicit can_target_fss(sc_core::sc_module_name n) : can_target(n) {}

    ~can_target_fss() {
        /* Printed when run()'s Module is destroyed on kernel teardown — fields
         * are plain recorded values, no kernel calls.  The exact numbers are the
         * ctest oracle (PASS_REGULAR_EXPRESSION). */
        std::printf("SC CAN TARGET PASS: rx=%llu last_id=0x%X last_b0=%u\n",
                    static_cast<unsigned long long>(rx_count),
                    last_id, last_byte0);
        std::fflush(stdout);
    }
};

#endif /* FSS_CAN_TARGET_SYSTEMC_FSS_H */
