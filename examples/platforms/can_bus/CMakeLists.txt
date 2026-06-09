# examples/platforms/can_bus — the CAN-bus platform matrix.
#
#   initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
#
# One platform; the matrix enumerates (hop1-transport, hop2-transport,
# device-language) and emits one ctest per viable combination, message-skipping
# any whose transport/toolchain is absent.  The platform is FAITHFUL: a SystemC
# TLM initiator emits TX register-writes, and a SystemC controller DERIVES the
# can::frame (Phase B-2) — the host hosts them, it does not drive frames.

if(NOT TARGET fss_inproc
   OR NOT TARGET fss_can_initiator_systemc
   OR NOT TARGET fss_can_controller_systemc)
    message(STATUS "examples/platforms/can_bus skipped — needs fss_inproc + the SC CAN initiator + controller")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_SIM_ID header not generated (jsonnet/python3)")
    return()
endif()

add_executable(fss_can_platform_host platform_host.c)
target_link_libraries(fss_can_platform_host PRIVATE
    fss-abi
    ${CMAKE_DL_LIBS})
target_include_directories(fss_can_platform_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_platform_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_platform_host
    fss_inproc fss_can_initiator_systemc fss_can_controller_systemc fss-sim-id-gen)

# Map a transport kind to its plugin file, and build the available hop-kind
# lists.  A hop kind is offered only if its transport plugin was built; the host
# itself forks per cross-process hop (shm/zenoh) using the universal open().
set(_HOP_PLUGIN_inproc "$<TARGET_FILE:fss_inproc>")
set(_HOP_KINDS inproc)
if(TARGET fss_shm)
    set(_HOP_PLUGIN_shm "$<TARGET_FILE:fss_shm>")
    list(APPEND _HOP_KINDS shm)
    add_dependencies(fss_can_platform_host fss_shm)
endif()
if(TARGET fss_zenoh)
    set(_HOP_PLUGIN_zenoh "$<TARGET_FILE:fss_zenoh>")
    list(APPEND _HOP_KINDS zenoh)
    add_dependencies(fss_can_platform_host fss_zenoh)
endif()

# Add one platform test: (hop1, hop2, device-language) → one ctest.
function(_can_bus_add_test hop1 hop2 dev_lang dev_target dev_file)
    set(_name platform_can_${hop1}_${hop2}_${dev_lang})
    add_test(NAME ${_name}
        COMMAND fss_can_platform_host
            --hop1 ${hop1}:${_HOP_PLUGIN_${hop1}}
            --hop2 ${hop2}:${_HOP_PLUGIN_${hop2}}
            --initiator  $<TARGET_FILE:fss_can_initiator_systemc>
            --controller $<TARGET_FILE:fss_can_controller_systemc>
            --device ${dev_file}
            --frames 16)
    set_tests_properties(${_name} PROPERTIES
        PASS_REGULAR_EXPRESSION "PLATFORM CAN PASS: acked=16/16"
        TIMEOUT 60)
    # Force the device artefact to be built before the test runs.
    add_dependencies(fss_can_platform_host ${dev_target})
endfunction()

# Device-language axis.  Each row gated on its artefact target existing.
# (Python joins in Phase 4 via the python-loader cdylib.)
set(_HOP1_KINDS ${_HOP_KINDS})   # round-trip hops (inproc identity / shm reply-ring / zenoh query-reply)
set(_HOP2_KINDS ${_HOP_KINDS})   # one-way hops    (inproc / shm one-way / zenoh pub-sub)

foreach(h1 ${_HOP1_KINDS})
    foreach(h2 ${_HOP2_KINDS})
        # The SystemC device's generic binding maps a can::frame onto b_transport
        # USING THE CARRIER META.  Every transport now carries the meta — inproc
        # preserves the live carrier, zenoh serialises it into the frame, and SHM
        # publishes it once per id into its shared meta table — so the SC device
        # runs over every hop (can::frame carries txn::Data inline; the deferred
        # pointer-payload work is only needed for by-pointer TLM carriers).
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
        # Python device (CPython-embedding loader) parses raw bytes like Rust, so
        # it needs no meta and works across every hop.
        if(TARGET fss_can_target_python)
            _can_bus_add_test(${h1} ${h2} python fss_can_target_python
                "$<TARGET_FILE:fss_can_target_python>")
        else()
            message(STATUS "platform_can_${h1}_${h2}_python skipped — fss_can_target_python not built (Python3 embed)")
        endif()
    endforeach()
endforeach()
