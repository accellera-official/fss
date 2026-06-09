# examples/platforms/can_bus — the CAN-bus platform matrix.
#
#   initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
#
# One platform; the matrix enumerates (hop1-transport, hop2-transport,
# device-language) and emits one ctest per viable combination, message-skipping
# any whose transport/toolchain is absent.  Phase 3a wires the all-inproc rows
# (hop1=hop2=inproc); shm/zenoh hops arrive in Phase 3b.

if(NOT TARGET fss_inproc OR NOT TARGET fss_can_controller OR NOT TARGET fss-known-carrier-can)
    message(STATUS "examples/platforms/can_bus skipped — needs fss_inproc + fss_can_controller + fss-known-carrier-can")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_SIM_ID header not generated (jsonnet/python3)")
    return()
endif()

add_executable(fss_can_platform_host platform_host.c)
target_link_libraries(fss_can_platform_host PRIVATE
    fss-abi
    fss-known-carrier-can
    ${CMAKE_DL_LIBS})
target_include_directories(fss_can_platform_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_platform_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_platform_host fss_inproc fss_can_controller fss-sim-id-gen)

# Map a transport kind to its plugin file.  Phase 3a: inproc only.
set(_HOP_PLUGIN_inproc "$<TARGET_FILE:fss_inproc>")

# Add one platform test: (hop1, hop2, device-language) → one ctest.
function(_can_bus_add_test hop1 hop2 dev_lang dev_target dev_file)
    set(_name platform_can_${hop1}_${hop2}_${dev_lang})
    add_test(NAME ${_name}
        COMMAND fss_can_platform_host
            --hop1 ${hop1}:${_HOP_PLUGIN_${hop1}}
            --hop2 ${hop2}:${_HOP_PLUGIN_${hop2}}
            --controller $<TARGET_FILE:fss_can_controller>
            --device ${dev_file}
            --frames 16)
    set_tests_properties(${_name} PROPERTIES
        PASS_REGULAR_EXPRESSION "PLATFORM CAN PASS: acked=16/16")
    # Force the device artefact to be built before the test runs.
    add_dependencies(fss_can_platform_host ${dev_target})
endfunction()

# Device-language axis.  Each row gated on its artefact target existing.
# (Python joins in Phase 4 via the python-loader cdylib.)
set(_HOP1_KINDS inproc)   # round-trip hops  (Phase 3b adds shm, zenoh)
set(_HOP2_KINDS inproc)   # one-way   hops   (Phase 3b adds shm, zenoh)

foreach(h1 ${_HOP1_KINDS})
    foreach(h2 ${_HOP2_KINDS})
        if(TARGET fss_can_target_systemc)
            _can_bus_add_test(${h1} ${h2} sc fss_can_target_systemc
                "$<TARGET_FILE:fss_can_target_systemc>")
        else()
            message(STATUS "platform_can_${h1}_${h2}_sc skipped — fss_can_target_systemc not built")
        endif()
        if(TARGET fss_can_target_rust)
            _can_bus_add_test(${h1} ${h2} rust fss_can_target_rust
                "${FSS_CAN_TARGET_RUST_LIB}")
        else()
            message(STATUS "platform_can_${h1}_${h2}_rust skipped — fss_can_target_rust not built (cargo)")
        endif()
        if(TARGET fss_can_target_fmi)
            _can_bus_add_test(${h1} ${h2} fmi fss_can_target_fmi
                "$<TARGET_FILE:fss_can_target_fmi>")
        else()
            message(STATUS "platform_can_${h1}_${h2}_fmi skipped — fss_can_target_fmi not built (FMI headers)")
        endif()
    endforeach()
endforeach()
