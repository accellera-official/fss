# fss_can_target_rust — Rust cdylib FSS artefact (CAN rx target).
#
# Built via cargo; the cdylib exports fss_create / fss_get_endpoint /
# fss_destroy and is loaded at runtime by a transport's open().
# Self-skips cleanly when cargo is absent.

find_program(CARGO_EXE cargo)
if(NOT CARGO_EXE)
    message(STATUS "examples/fss-artefacts/fss_can_target_rust skipped — cargo not found")
    return()
endif()

set(RUST_TARGET_DIR ${CMAKE_CURRENT_BINARY_DIR}/target)

# Platform-specific cdylib filename.
if(APPLE)
    set(_RUST_LIB_NAME libfss_can_target_rust.dylib)
elseif(WIN32)
    set(_RUST_LIB_NAME fss_can_target_rust.dll)
else()
    set(_RUST_LIB_NAME libfss_can_target_rust.so)
endif()

set(RUST_CDYLIB_OUTPUT ${RUST_TARGET_DIR}/release/${_RUST_LIB_NAME})

# Copy the built lib to a known location in the binary dir so generators
# (Xcode, MSVC) don't mix it up with config sub-dirs.
set(FSS_CAN_TARGET_RUST_LIB ${CMAKE_CURRENT_BINARY_DIR}/${_RUST_LIB_NAME}
    CACHE INTERNAL "Path to the fss_can_target_rust cdylib")

add_custom_command(
    OUTPUT ${FSS_CAN_TARGET_RUST_LIB}
    COMMAND ${CARGO_EXE} build --offline --release
            --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml
            --target-dir ${RUST_TARGET_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy
            ${RUST_CDYLIB_OUTPUT} ${FSS_CAN_TARGET_RUST_LIB}
    DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/lib.rs
    COMMENT "cargo build fss_can_target_rust cdylib"
    VERBATIM)

add_custom_target(fss_can_target_rust ALL
    DEPENDS ${FSS_CAN_TARGET_RUST_LIB})
