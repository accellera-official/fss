# fss_can_controller_systemc — the SystemC/TLM CAN controller: receives a TLM
# register-write on "tx" and derives a can::frame out "can_tx".  Built via the
# systemc_tlm helper (static SystemC-no-main + RTLD_LOCAL packaging) so its
# tlm_generic_payload ABI matches the SC initiator's for the live-gp fast path —
# even though it runs no kernel (the derive is a pure translate).

if(NOT COMMAND fss_systemc_tlm_add_module)
    message(STATUS "fss_can_controller_systemc: fss_systemc_tlm_add_module not available — skipping")
    return()
endif()
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_can_controller_systemc: skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()
if(NOT TARGET fss-known-carrier-can)
    message(STATUS "fss_can_controller_systemc: skipped — fss-known-carrier-can not available (FSS_CAN_ID/META)")
    return()
endif()

fss_systemc_tlm_add_module(fss_can_controller_systemc
    SOURCES
        controller.cpp)

# FSS_CAN_ID / FSS_CAN_META (the carrier it emits) — the helper wires the TLM id.
target_include_directories(fss_can_controller_systemc PRIVATE
    $<TARGET_PROPERTY:fss-known-carrier-can,INTERFACE_INCLUDE_DIRECTORIES>)
add_dependencies(fss_can_controller_systemc fss-can-id-gen)
