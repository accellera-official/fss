# fss_sc_initiator — FSS-binding wrap of a minimal SystemC TLM initiator.
#
# The initiator-socket mirror of fss_sc_spi_memory: the artefact wrapper
# discovers the model's TLM initiator socket and exposes it as an FSS
# endpoint that SENDS carriers.  Used by examples/fss_sc_sc_federation.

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

fss_systemc_tlm_add_module(fss_sc_initiator
    SOURCES
        module_main.cpp)
