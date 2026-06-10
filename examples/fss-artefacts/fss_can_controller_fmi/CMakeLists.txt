# examples/fss_can_controller_fmi — FSS artefact wrapping the can_controller FMU
# as the faithful CAN controller: receives a TLM transmit request on "tx", feeds
# the FMU, lets time pass across a step, harvests the emitted frame and forwards
# it as a can::frame on "can_tx".
#
# Owns all CAN/TLM logic; uses the generic languages/fmi binding + languages/core-c
# (flatten + meta resolve).  Self-skips if FMI headers / fss-fmi / the carrier
# headers are unavailable.

if(NOT (FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR))
    message(STATUS "examples/fss_can_controller_fmi: skipped — FMI headers not available")
    return()
endif()
if(NOT TARGET fss-fmi)
    message(STATUS "examples/fss_can_controller_fmi: skipped — fss-fmi not built (languages/fmi)")
    return()
endif()
if(NOT FSS_TLM_ID_HEADER_AVAILABLE OR NOT TARGET fss-known-carrier-tlm
   OR NOT TARGET fss-known-carrier-can)
    message(STATUS "examples/fss_can_controller_fmi: skipped — TLM/CAN carrier headers not generated")
    return()
endif()

add_library(fss_can_controller_fmi MODULE can_fmi_ctrl.c)
set_target_properties(fss_can_controller_fmi PROPERTIES
    PREFIX ""
    OUTPUT_NAME fss_can_controller_fmi
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_include_directories(fss_can_controller_fmi PRIVATE ${FMI_LS_BUS_HEADERS_DIR})
target_link_libraries(fss_can_controller_fmi PRIVATE
    fss-fmi
    fss-known-carrier-tlm
    fss-known-carrier-can
    fss-lang-c-meta
    fss-abi)

target_compile_definitions(fss_can_controller_fmi PRIVATE
    FSS_FMU_PATH="$<TARGET_FILE:can_controller>")
add_dependencies(fss_can_controller_fmi can_controller fss-tlm-id-gen fss-can-id-gen)
