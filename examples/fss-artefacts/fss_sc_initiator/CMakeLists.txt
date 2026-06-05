# fss_sc_initiator — FSS-binding wrap of example-models/sc_min_initiator.
#
# The initiator-socket mirror of fss_sc_spi_memory: the artefact wrapper
# discovers the model's TLM initiator socket and exposes it as an FSS
# endpoint that SENDS carriers.  Used by federations/fss_sc_sc_federation.

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_sc_initiator: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()

# The SystemC artefact's receiver/sender (artefact.h) includes the generated
# fss/known_carriers/tlm_id.h for the Path-1 id stamp.
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_sc_initiator: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

set(_SC_MIN_INI_DIR "${CMAKE_SOURCE_DIR}/examples/example-models/sc_min_initiator")

fss_systemc_tlm_add_module(fss_sc_initiator
    SOURCES
        module_main.cpp
        "${_SC_MIN_INI_DIR}/sc_min_initiator.cpp")

target_include_directories(fss_sc_initiator PRIVATE
    "${_SC_MIN_INI_DIR}")

