# fss_can_inproc_to_rust — C host sending 16 can::frames to a Rust FSS artefact.
#
# Gates on: cargo present (fss_can_target_rust), fss_inproc, fss-known-carrier-can.

find_program(CARGO_EXE cargo)
if(NOT CARGO_EXE)
    message(STATUS "examples/federations/fss_can_inproc_to_rust skipped — cargo not found")
    return()
endif()

if(NOT TARGET fss_inproc)
    message(STATUS "examples/federations/fss_can_inproc_to_rust skipped — fss_inproc not built")
    return()
endif()

if(NOT TARGET fss-known-carrier-can)
    message(STATUS "examples/federations/fss_can_inproc_to_rust skipped — fss-known-carrier-can not available")
    return()
endif()

if(NOT TARGET fss_can_target_rust)
    message(STATUS "examples/federations/fss_can_inproc_to_rust skipped — fss_can_target_rust not built")
    return()
endif()

add_executable(fss_can_inproc_to_rust_host federation.c)
target_link_libraries(fss_can_inproc_to_rust_host PRIVATE
    fss-abi
    fss-known-carrier-can
    ${CMAKE_DL_LIBS})
set_target_properties(fss_can_inproc_to_rust_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_inproc_to_rust_host fss_inproc fss_can_target_rust)

add_test(
    NAME fss_can_inproc_to_rust
    COMMAND fss_can_inproc_to_rust_host
        $<TARGET_FILE:fss_inproc>
        ${FSS_CAN_TARGET_RUST_LIB})
set_tests_properties(fss_can_inproc_to_rust PROPERTIES
    PASS_REGULAR_EXPRESSION "RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15")
