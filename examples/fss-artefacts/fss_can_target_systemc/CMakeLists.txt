# fss_can_target_systemc — FSS-binding wrap of the can_systemc can_target model
# (the SystemC member of the CAN-target corpus; exposes inbound endpoint "can_rx").

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_can_target_systemc: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()

# The SystemC artefact's receiver (artefact.h) includes the generated
# fss/known_carriers/tlm_id.h for the live-cast / meta-resolve paths.
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_can_target_systemc: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

set(_SC_CAN_DIR "${CMAKE_SOURCE_DIR}/examples/example-models/can_systemc")

# can_target is header-only — module_main.cpp is the only translation unit.
fss_systemc_tlm_add_module(fss_can_target_systemc
    SOURCES
        module_main.cpp)

target_include_directories(fss_can_target_systemc PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${_SC_CAN_DIR}")
