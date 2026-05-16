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
# that uses ONLY the generated API.
#
# NOTE: The generator currently emits bag-based accessors.  The bag
# mechanism has been deleted (Phase D-full).  The generator needs
# migration to emit carrier-based code.  The test is disabled until
# that migration is complete.
set(GEN_OUT ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN_OUT})
file(MAKE_DIRECTORY ${GEN_OUT}/fss)

fss_gen_typed_c(
    ${CMAKE_SOURCE_DIR}/interface-examples/fss-basics.cddl
    ${GEN_OUT}/fss/basics_gen.h
    ${GEN_OUT}/fss/basics_gen.c
    fss-community-basics
    fss-community:basics)

# fss-basics-gen library and test disabled pending generator migration.
# add_library(fss-basics-gen STATIC ${GEN_OUT}/fss/basics_gen.c)
# ...

add_custom_target(fss-gen-demo
    DEPENDS fss-gen-typed-c-bin
    COMMENT "fss-gen-typed-c: regenerate demo headers (test disabled pending migration)")
