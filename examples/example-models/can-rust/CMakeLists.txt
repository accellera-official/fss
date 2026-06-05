# examples/can-rust — clean, FSS-independent CAN target as a Rust crate.
#
# Built with cargo at build time (out-of-source target dir); the self-test
# binary is run as the ctest.  No crate dependencies, so --offline builds.

find_program(CARGO_EXE cargo)
if(NOT CARGO_EXE)
    message(STATUS "examples/can-rust skipped — cargo not found")
    return()
endif()

set(RUST_TARGET_DIR ${CMAKE_CURRENT_BINARY_DIR}/target)
set(RUST_BIN ${CMAKE_CURRENT_BINARY_DIR}/can_target_selftest)

add_custom_command(
    OUTPUT ${RUST_BIN}
    COMMAND ${CARGO_EXE} build --offline --release
            --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml
            --target-dir ${RUST_TARGET_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy
            ${RUST_TARGET_DIR}/release/can_target_selftest ${RUST_BIN}
    COMMENT "cargo build rust can_target"
    VERBATIM)
add_custom_target(can_target_rust ALL DEPENDS ${RUST_BIN})

add_test(NAME can_rust COMMAND ${RUST_BIN})
