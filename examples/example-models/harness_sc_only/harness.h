/* harness.h — sc_module that consumes configuration and wires the three benchmark child modules. */

#pragma once

#include "initiator.h"
#include "spi_controller.h"
#include "spi_memory.h"

#include <cci_configuration>
#include <memory>

class harness : public sc_core::sc_module
{
public:
    cci::cci_param<std::string> memory_kind{
        "memory_kind", "unknown",
        "Which memory child to construct.  Must be set by the parent; "
        "supported values today: sc_memory."
    };

    explicit harness(sc_core::sc_module_name n);

private:
    std::unique_ptr<initiator>      cpu;
    std::unique_ptr<spi_controller> ctrl;
    std::unique_ptr<spi_memory>     mem;
};
