# examples/fss_can_target_fmi — FSS artefact module that wraps the can_target FMU.
#
# Owns ALL CAN-specific logic: FMI-LS-BUS CanTransmit serialisation,
# VR constants, carrier parsing, and self-check.
#
# Produces:
#   fss_can_target_fmi  — FSS MODULE (dlopen-loadable artefact)
#   fss_can_target_fmi_host — pure-C test host
#   test: fss_fmi_can_rx
#
# Self-skips if FMI headers or fss-known-carrier-can are unavailable,
# or if fss-fmi binding or fss_inproc are not built.

if(NOT (FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR))
    message(STATUS "examples/fss_can_target_fmi: skipped — FMI headers not available")
    return()
endif()

if(NOT TARGET fss-known-carrier-can)
    message(STATUS "examples/fss_can_target_fmi: skipped — fss-known-carrier-can not available")
    return()
endif()

if(NOT TARGET fss_inproc)
    message(STATUS "examples/fss_can_target_fmi: skipped — fss_inproc not built")
    return()
endif()

if(NOT TARGET fss-fmi)
    message(STATUS "examples/fss_can_target_fmi: skipped — fss-fmi not built (languages/fmi)")
    return()
endif()

# The FSS artefact MODULE: a loadable plugin exporting fss_create/get_endpoint/destroy.
add_library(fss_can_target_fmi MODULE can_fmi_rx.c)
set_target_properties(fss_can_target_fmi PROPERTIES
    PREFIX ""
    OUTPUT_NAME fss_can_target_fmi
)
target_include_directories(fss_can_target_fmi PRIVATE
    ${FMI_LS_BUS_HEADERS_DIR}
)
target_link_libraries(fss_can_target_fmi PRIVATE
    fss-fmi
    fss-known-carrier-can
    fss-abi
)

# Bake the can_target FMU path at compile time (mirrors harness_fmi_can).
target_compile_definitions(fss_can_target_fmi PRIVATE
    FSS_FMU_PATH="$<TARGET_FILE:can_target>"
)
add_dependencies(fss_can_target_fmi can_target)

# The test host binary.
add_executable(fss_can_target_fmi_host fmi_can_rx_host.c)
target_link_libraries(fss_can_target_fmi_host PRIVATE
    fss-abi
    fss-known-carrier-can
    ${CMAKE_DL_LIBS}
)
add_dependencies(fss_can_target_fmi_host fss_can_target_fmi fss_inproc)

# Register the test.
add_test(
    NAME fss_fmi_can_rx
    COMMAND fss_can_target_fmi_host
        $<TARGET_FILE:fss_inproc>
        $<TARGET_FILE:fss_can_target_fmi>
)
