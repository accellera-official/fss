# fss_spi_controller_systemc — FSS-binding wrap of the spi_controller bridge.
# Exposes both endpoint directions ("in" = target, "out" = initiator) so it can
# sit in the middle of a federation (initiator -> controller -> memory).

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_spi_controller_systemc: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()

if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_spi_controller_systemc: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

set(_SC_CTRL_DIR "${CMAKE_SOURCE_DIR}/examples/example-models/spi_controller_systemc")

fss_systemc_tlm_add_module(fss_spi_controller_systemc
    SOURCES
        module_main.cpp
        "${_SC_CTRL_DIR}/spi_controller_systemc.cpp")

target_include_directories(fss_spi_controller_systemc PRIVATE
    "${_SC_CTRL_DIR}")
