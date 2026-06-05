# fss_simple_initiator_systemc — FSS-binding wrap of example-models/simple_initiator_systemc.
#
# The initiator-socket mirror of fss_spi_memory_systemc: the artefact wrapper
# discovers the model's TLM initiator socket and exposes it as an FSS
# endpoint that SENDS carriers.  Used by federations/fss_sc_sc_federation.

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_simple_initiator_systemc: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()

# The SystemC artefact's receiver/sender (artefact.h) includes the generated
# fss/known_carriers/tlm_id.h for the Path-1 id stamp.
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_simple_initiator_systemc: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

set(_SC_MIN_INI_DIR "${CMAKE_SOURCE_DIR}/examples/example-models/simple_initiator_systemc")

fss_systemc_tlm_add_module(fss_simple_initiator_systemc
    SOURCES
        module_main.cpp
        "${_SC_MIN_INI_DIR}/simple_initiator_systemc.cpp")

target_include_directories(fss_simple_initiator_systemc PRIVATE
    "${_SC_MIN_INI_DIR}")

