# examples/can-fmi-fss — FSS artefact module that wraps the can_target FMU.
#
# Owns ALL CAN-specific logic: FMI-LS-BUS CanTransmit serialisation,
# VR constants, carrier parsing, and self-check.
#
# Produces:
#   can-fmi-fss-module  — FSS MODULE (dlopen-loadable artefact)
#   fmi_can_rx_host     — pure-C test host
#   test: fss_fmi_can_rx
#
# Self-skips if FMI headers or fss-known-carrier-can are unavailable,
# or if fss-fmi binding or fss_inproc are not built.

if(NOT (FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR))
    message(STATUS "examples/can-fmi-fss: skipped — FMI headers not available")
    return()
endif()

if(NOT TARGET fss-known-carrier-can)
    message(STATUS "examples/can-fmi-fss: skipped — fss-known-carrier-can not available")
    return()
endif()

if(NOT TARGET fss_inproc)
    message(STATUS "examples/can-fmi-fss: skipped — fss_inproc not built")
    return()
endif()

if(NOT TARGET fss-fmi)
    message(STATUS "examples/can-fmi-fss: skipped — fss-fmi not built (languages/fmi)")
    return()
endif()

# The FSS artefact MODULE: a loadable plugin exporting fss_create/get_endpoint/destroy.
add_library(can-fmi-fss-module MODULE can_fmi_rx.c)
set_target_properties(can-fmi-fss-module PROPERTIES
    PREFIX ""
    OUTPUT_NAME can_fmi_rx
)
target_include_directories(can-fmi-fss-module PRIVATE
    ${FMI_LS_BUS_HEADERS_DIR}
)
target_link_libraries(can-fmi-fss-module PRIVATE
    fss-fmi
    fss-known-carrier-can
    fss-abi
)

# Bake the can_target FMU path at compile time (mirrors harness_fmi_can).
target_compile_definitions(can-fmi-fss-module PRIVATE
    FSS_FMU_PATH="$<TARGET_FILE:can_target>"
)
add_dependencies(can-fmi-fss-module can_target)

# The test host binary.
add_executable(fmi_can_rx_host fmi_can_rx_host.c)
target_link_libraries(fmi_can_rx_host PRIVATE
    fss-abi
    fss-known-carrier-can
    ${CMAKE_DL_LIBS}
)
add_dependencies(fmi_can_rx_host can-fmi-fss-module fss_inproc)

# Register the test.
add_test(
    NAME fss_fmi_can_rx
    COMMAND fmi_can_rx_host
        $<TARGET_FILE:fss_inproc>
        $<TARGET_FILE:can-fmi-fss-module>
)
