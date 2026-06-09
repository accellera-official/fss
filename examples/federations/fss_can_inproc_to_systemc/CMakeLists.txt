# fss_can_inproc_to_systemc — C host sending 16 can::frames to the SystemC CAN
# target artefact over inproc.  Verifies the SC device of the CAN corpus + the
# binding's inline-txn::Data mapping.  Gates on fss_inproc, the SC artefact, and
# the generated CAN id/meta header.

if(NOT TARGET fss_inproc)
    message(STATUS "examples/federations/fss_can_inproc_to_systemc skipped — fss_inproc not built")
    return()
endif()
if(NOT TARGET fss_can_target_systemc)
    message(STATUS "examples/federations/fss_can_inproc_to_systemc skipped — fss_can_target_systemc not built")
    return()
endif()
if(NOT TARGET fss-known-carrier-can)
    message(STATUS "examples/federations/fss_can_inproc_to_systemc skipped — fss-known-carrier-can not available")
    return()
endif()
# federation.c sends sim::event{Started/Stopped}, so it needs FSS_SIM_ID.
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/federations/fss_can_inproc_to_systemc skipped — FSS_SIM_ID header not generated")
    return()
endif()

add_executable(fss_can_inproc_to_systemc_host federation.c)
target_link_libraries(fss_can_inproc_to_systemc_host PRIVATE
    fss-abi
    fss-known-carrier-can
    ${CMAKE_DL_LIBS})
target_include_directories(fss_can_inproc_to_systemc_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_inproc_to_systemc_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_inproc_to_systemc_host fss_inproc fss_can_target_systemc fss-sim-id-gen)

add_test(
    NAME fss_can_inproc_to_systemc
    COMMAND fss_can_inproc_to_systemc_host
        $<TARGET_FILE:fss_inproc>
        $<TARGET_FILE:fss_can_target_systemc>)
set_tests_properties(fss_can_inproc_to_systemc PROPERTIES
    PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15")
