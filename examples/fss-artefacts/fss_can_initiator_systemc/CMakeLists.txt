# fss_can_initiator_systemc — FSS wrap of the can_systemc can_initiator model
# (SystemC CAN initiator; outbound endpoint "socket", sends N TX writes on Started).

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_can_initiator_systemc: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_can_initiator_systemc: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

set(_SC_CAN_DIR "${CMAKE_SOURCE_DIR}/examples/example-models/can_systemc")

fss_systemc_tlm_add_module(fss_can_initiator_systemc
    SOURCES
        module_main.cpp)

target_include_directories(fss_can_initiator_systemc PRIVATE
    "${_SC_CAN_DIR}")
