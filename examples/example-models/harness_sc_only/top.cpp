/* top.cpp — bootstraps the broker, sets configuration overrides,
   constructs the top-level harness module. */

#include "harness.h"
#include <cci_configuration>
#include <cci/utils/broker.h>
#include <cstdlib>

int sc_main(int argc, char *argv[])
{
    cci::cci_register_broker(new cci_utils::broker("global_broker"));

    auto broker = cci::cci_get_global_broker(cci::cci_originator("top.cpp"));

    /* Configuration owned by sc_main.  These presets are written to the broker
       before any module is constructed, so each cci_param picks them up at
       construction time.  This mirrors the FSS pattern: a parent provides
       bootstrap config to its child. */

    /* Topology choice: which memory child the harness should construct. */
    broker.set_preset_cci_value("top.memory_kind",
                                 cci::cci_value(std::string("sc_memory")));

    /* Override module defaults so we can see configuration making a difference
       in the run output. */
    broker.set_preset_cci_value("top.mem.size",
                                 cci::cci_value(size_t(8192)));               // default 4096
    broker.set_preset_cci_value("top.ctrl.naughty_wait",
                                 cci::cci_value(sc_core::sc_time(2, sc_core::SC_NS))); // default 1 ns

    /* argv[1] optionally overrides the per-phase op count. */
    if (argc > 1) {
        const uint64_t n_ops = (uint64_t)std::atoll(argv[1]);
        broker.set_preset_cci_value("top.cpu.n_ops", cci::cci_value(n_ops));
    }

    harness top("top");
    sc_core::sc_start();
    return 0;
}
