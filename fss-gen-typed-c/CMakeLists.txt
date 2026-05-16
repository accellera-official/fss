# fss-gen-typed-c — Rust codegen, optionally integrated into the build.
#
# Detects cargo at configure time.  If absent, declares no targets
# (the hand-written headers in fss-runtime-c/include/fss/ remain
# canonical).  If present, declares custom targets that re-run the
# codegen on changed CDDL inputs.

find_program(CARGO_EXE cargo)
if(NOT CARGO_EXE)
    message(STATUS "fss-gen-typed-c: cargo not found; codegen targets disabled")
    return()
endif()

set(GEN_BIN ${CMAKE_CURRENT_BINARY_DIR}/release/fss-gen-typed-c)

# Cargo build target.
add_custom_command(
    OUTPUT  ${GEN_BIN}
    COMMAND ${CARGO_EXE} build --release
            --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml
            --target-dir    ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml
            ${CMAKE_CURRENT_SOURCE_DIR}/src/main.rs
    COMMENT "cargo build fss-gen-typed-c"
    VERBATIM)

add_custom_target(fss-gen-typed-c-bin DEPENDS ${GEN_BIN})

# Helper: generate header AND optional impl for a CDDL package.
function(fss_gen_typed_c CDDL HEADER IMPL PREFIX PACKAGE)
    if(IMPL)
        add_custom_command(
            OUTPUT  ${HEADER} ${IMPL}
            COMMAND ${GEN_BIN}
                    --input        ${CDDL}
                    --output       ${HEADER}
                    --output-impl  ${IMPL}
                    --prefix       ${PREFIX}
                    --package      ${PACKAGE}
            DEPENDS ${CDDL} ${GEN_BIN}
            COMMENT "fss-gen-typed-c: ${CDDL} → ${HEADER} + ${IMPL}"
            VERBATIM)
    else()
        add_custom_command(
            OUTPUT  ${HEADER}
            COMMAND ${GEN_BIN}
                    --input   ${CDDL}
                    --output  ${HEADER}
                    --prefix  ${PREFIX}
                    --package ${PACKAGE}
            DEPENDS ${CDDL} ${GEN_BIN}
            COMMENT "fss-gen-typed-c: ${CDDL} → ${HEADER}"
            VERBATIM)
    endif()
endfunction()

# Generate fss-basics header + implementation, build a small library
# that uses ONLY the generated API.  This is the proof of feature
# parity: if the library builds and a round-trip test against it
# passes, the codegen produces working code for fss-basics.cddl.
set(GEN_OUT ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN_OUT})
file(MAKE_DIRECTORY ${GEN_OUT}/fss)

fss_gen_typed_c(
    ${CMAKE_SOURCE_DIR}/interface-examples/fss-basics.cddl
    ${GEN_OUT}/fss/basics_gen.h
    ${GEN_OUT}/fss/basics_gen.c
    fss-community-basics
    fss-community:basics)

add_library(fss-basics-gen STATIC ${GEN_OUT}/fss/basics_gen.c)
target_include_directories(fss-basics-gen PUBLIC
    ${GEN_OUT}
    ${CMAKE_SOURCE_DIR}/fss-runtime-c/include)
target_link_libraries(fss-basics-gen PUBLIC fss-runtime-c)

add_custom_target(fss-gen-demo
    DEPENDS fss-basics-gen
    COMMENT "fss-gen-typed-c: regenerate demo headers and verify they compile")

# Smoke test: tiny program that uses ONLY the generated accessors
# to encode + decode a bag through CBOR.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gen.c)
    add_executable(fss_test_gen tests/test_gen.c)
    target_link_libraries(fss_test_gen PRIVATE fss-basics-gen)
    add_custom_target(test-gen
        COMMAND $<TARGET_FILE:fss_test_gen>
        DEPENDS fss_test_gen
        USES_TERMINAL
        COMMENT "Running generated-API round-trip test")
endif()
