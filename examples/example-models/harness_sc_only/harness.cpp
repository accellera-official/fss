/* harness.cpp — constructs and wires child modules, switching on memory_kind. */

#include "harness.h"

harness::harness(sc_core::sc_module_name n) : sc_core::sc_module(n)
{
    cpu  = std::make_unique<initiator>("cpu");
    ctrl = std::make_unique<spi_controller>("ctrl");

    /* memory_kind picks which target sits behind the SPI controller.
       The default ("unknown") means the parent did not configure the harness;
       fail loudly rather than silently picking something. */
    if (memory_kind.get_value() == "sc_memory") {
        mem = std::make_unique<spi_memory>("mem");
    } else {
        std::string msg = "memory_kind = '" + memory_kind.get_value()
                        + "' is not supported (parent must set "
                          "top.memory_kind; supported: sc_memory)";
        SC_REPORT_FATAL("harness", msg.c_str());
    }

    cpu->socket.bind(ctrl->target_socket);
    ctrl->initiator_socket.bind(mem->socket);
}
