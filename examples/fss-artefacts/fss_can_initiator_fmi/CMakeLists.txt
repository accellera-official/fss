# examples/fss_can_initiator_fmi — FSS artefact wrapping the can_initiator FMU
# as the faithful CAN initiator: harvests each CanTransmit op the FMU emits and
# maps it to a flat tlm::transaction TX-write on "socket" (started via fss/sim).
#
# Owns all CAN/TLM logic; uses the generic languages/fmi binding for FMI-3.0
# mechanics and languages/core-c for the flat-carrier flatten + meta resolve.
# Self-skips if FMI headers / fss-fmi / the TLM carrier header are unavailable.

if(NOT (FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR))
    message(STATUS "examples/fss_can_initiator_fmi: skipped — FMI headers not available")
    return()
endif()
if(NOT TARGET fss-fmi)
    message(STATUS "examples/fss_can_initiator_fmi: skipped — fss-fmi not built (languages/fmi)")
    return()
endif()
if(NOT FSS_TLM_ID_HEADER_AVAILABLE OR NOT TARGET fss-known-carrier-tlm)
    message(STATUS "examples/fss_can_initiator_fmi: skipped — FSS_TLM_ID/META header not generated")
    return()
endif()

add_library(fss_can_initiator_fmi MODULE can_fmi_tx.c)
set_target_properties(fss_can_initiator_fmi PROPERTIES
    PREFIX ""
    OUTPUT_NAME fss_can_initiator_fmi
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_include_directories(fss_can_initiator_fmi PRIVATE ${FMI_LS_BUS_HEADERS_DIR})
target_link_libraries(fss_can_initiator_fmi PRIVATE
    fss-fmi
    fss-known-carrier-tlm
    fss-lang-c-meta
    fss-abi)

# Bake the can_initiator FMU path at compile time (mirrors harness_fmi_can).
target_compile_definitions(fss_can_initiator_fmi PRIVATE
    FSS_FMU_PATH="$<TARGET_FILE:can_initiator>")
add_dependencies(fss_can_initiator_fmi can_initiator fss-tlm-id-gen)
