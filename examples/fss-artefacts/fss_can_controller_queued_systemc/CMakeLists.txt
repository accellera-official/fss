# fss_can_controller_queued_systemc — the time-sync bench's CAN controller: a
# kernel-bearing SystemC controller with a bounded TX FIFO drained on its own
# clock (WRITE=enqueue, READ=free-space poll, drain SC_THREAD emits can::frame).

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_can_controller_queued_systemc: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_can_controller_queued_systemc: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()
if(NOT TARGET fss-known-carrier-can)
    message(STATUS "fss_can_controller_queued_systemc: skipped — fss-known-carrier-can not available (FSS_CAN_ID/META)")
    return()
endif()

fss_systemc_tlm_add_module(fss_can_controller_queued_systemc
    SOURCES
        controller_queued.cpp)

target_include_directories(fss_can_controller_queued_systemc PRIVATE
    $<TARGET_PROPERTY:fss-known-carrier-can,INTERFACE_INCLUDE_DIRECTORIES>)
add_dependencies(fss_can_controller_queued_systemc fss-can-id-gen)
