# fss_can_chain_sc — the faithful all-SystemC CAN chain over in-proc:
# can_initiator -(TLM TX-write)-> can_controller -(can::frame)-> can_target.
# Proves the controller's TLM->can::frame derive + the live-gp fast path.

if(NOT TARGET fss_inproc OR NOT TARGET fss_can_initiator_systemc
   OR NOT TARGET fss_can_controller_systemc OR NOT TARGET fss_can_target_systemc)
    message(STATUS "examples/federations/fss_can_chain_sc skipped — needs fss_inproc + the SC CAN initiator/controller/target")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/federations/fss_can_chain_sc skipped — FSS_SIM_ID header not generated")
    return()
endif()

add_executable(fss_can_chain_sc chain_sc.c)
target_link_libraries(fss_can_chain_sc PRIVATE ${CMAKE_DL_LIBS} fss-abi)
target_include_directories(fss_can_chain_sc PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_chain_sc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_chain_sc
    fss_inproc fss_can_initiator_systemc fss_can_controller_systemc
    fss_can_target_systemc fss-sim-id-gen)

add_test(NAME fss_can_chain_sc
         COMMAND fss_can_chain_sc
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_can_initiator_systemc>
                 $<TARGET_FILE:fss_can_controller_systemc>
                 $<TARGET_FILE:fss_can_target_systemc>)
set_tests_properties(fss_can_chain_sc PROPERTIES
    PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
    TIMEOUT 60)
