# fss_sc_spi_memory — FSS-binding wrap of the sc_spi_memory model.

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_sc_spi_memory: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()

# The SystemC artefact's receiver (artefact.h) includes the generated
# fss/known_carriers/tlm_id.h for the Path-A id check / Path-B resolver.
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_sc_spi_memory: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

set(_SC_SPI_MEM_DIR "${CMAKE_SOURCE_DIR}/examples/sc_spi_memory")

fss_systemc_tlm_add_module(fss_sc_spi_memory
    SOURCES
        module_main.cpp
        "${_SC_SPI_MEM_DIR}/spi_memory.cpp")

target_include_directories(fss_sc_spi_memory PRIVATE
    "${_SC_SPI_MEM_DIR}")

if(TARGET fss_load_probe)
    enable_testing()
    add_test(NAME fss_sc_spi_memory_load
             COMMAND $<TARGET_FILE:fss_load_probe>
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_sc_spi_memory>)
endif()
