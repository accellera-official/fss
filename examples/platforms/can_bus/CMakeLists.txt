# examples/platforms/can_bus — the FULL CAN-bus platform matrix.
#
#   initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
#
# The platform is FAITHFUL: an initiator emits TLM TX register-WRITEs, a
# controller DERIVES the can::frame, a device receives it.  Each of the three
# roles exists in several languages, joined by a transport per hop.  This file
# enumerates the whole product
#       initiator × controller × device × hop1 × hop2
# and emits one ctest per combination (test name
# platform_can_<h1>_<h2>_<init>_<ctrl>_<dev>, label "platform_matrix"), gating
# only on which artefacts were actually built.  NO combination is carrier-
# infeasible: a non-C++ controller handed an in-proc LIVE C++ payload simply
# declines the producer's native fast path (its core::TypeId won't match) and
# reads the carrier at the meta-described offsets — interoperating through the
# meta, not a shared C++ ABI, which is the whole point of the standard (see
# typeid-crosslang-decision).  The host drives any artefact by path.
#
# RUNNING THE MATRIX: every cell passes, but the CROSS-PROCESS cells each fork
# children running time-synced kernels, so under -j parallel OVERSUBSCRIPTION a
# handful of random cross-process cells hit a known, PRE-EXISTING deadlock: a
# synchronous cross-kernel b_transport into a node that is time-SUSPENDED at its
# bound cannot be serviced (the suspended kernel wakes on the doorbell but
# re-suspends before its dispatch thread runs), and if the caller must itself
# advance to release that suspend, the two stall.  CPU starvation widens the race
# window.  This is NOT the readiness wave and NOT a broken cell — it is the
# passive/zero-handoff b_transport path that psystemc provides (see
# docs/design/open-issues.md).  Until then, let ctest absorb the transient:
#     ctest -L platform_matrix -j6 --repeat until-pass:3
# The all-inproc cells (no forking) are unconditionally stable; every cross-
# process cell is rock-solid in isolation.

if(NOT TARGET fss_inproc)
    message(STATUS "examples/platforms/can_bus skipped — fss_inproc not built")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_SIM_ID header not generated (jsonnet/python3)")
    return()
endif()
if(NOT FSS_CONFIG_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_CONFIG_ID header not generated (jsonnet/python3)")
    return()
endif()
if(NOT FSS_TIME_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_TIME_ID header not generated (jsonnet/python3)")
    return()
endif()
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_TLM_ID header not generated (jsonnet/python3)")
    return()
endif()
if(NOT FSS_CAN_ID_HEADER_AVAILABLE)
    message(STATUS "examples/platforms/can_bus skipped — FSS_CAN_ID header not generated (jsonnet/python3)")
    return()
endif()

add_executable(fss_can_platform_host platform_host.c)
target_link_libraries(fss_can_platform_host PRIVATE
    fss-abi fss-placement
    ${CMAKE_DL_LIBS})
target_include_directories(fss_can_platform_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-config-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-time-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-known-carrier-tlm,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-known-carrier-can,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_platform_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_platform_host fss_inproc fss-sim-id-gen fss-config-id-gen fss-time-id-gen fss-tlm-id-gen fss-can-id-gen)

# Phase-5 rework: the CAN platform driven by the DATA-DRIVEN orchestrator engine
# (matrix_host builds the plan via can_plan, fss_orchestrate runs it), replacing
# the three hand-coded launchers + the privileged in-proc path of the old
# agent_host.c.  Built alongside platform_host, which stays the green 256-cell
# oracle.  Same CLI.
add_executable(fss_can_matrix_host matrix_host.c can_plan.c)
target_link_libraries(fss_can_matrix_host PRIVATE
    fss-abi fss-orch-engine ${CMAKE_DL_LIBS})
# The generic agent is a separate binary; the engine execs it by path.
if(TARGET fss-agent-c)
    add_dependencies(fss_can_matrix_host fss-agent-c)
endif()
target_include_directories(fss_can_matrix_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-config-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-time-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-known-carrier-tlm,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-known-carrier-can,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_matrix_host PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_matrix_host fss_inproc fss-sim-id-gen fss-config-id-gen fss-time-id-gen fss-tlm-id-gen fss-can-id-gen)

# Transport (hop) axis: a kind is offered only if its plugin was built; the host
# forks per cross-process hop (shm/zenoh) via the universal open().
set(_HOP_PLUGIN_inproc "$<TARGET_FILE:fss_inproc>")
set(_HOP_KINDS inproc)
if(TARGET fss_shm)
    set(_HOP_PLUGIN_shm "$<TARGET_FILE:fss_shm>")
    list(APPEND _HOP_KINDS shm)
    add_dependencies(fss_can_platform_host fss_shm)
    add_dependencies(fss_can_matrix_host fss_shm)
endif()
if(TARGET fss_zenoh)
    set(_HOP_PLUGIN_zenoh "$<TARGET_FILE:fss_zenoh>")
    list(APPEND _HOP_KINDS zenoh)
    add_dependencies(fss_can_platform_host fss_zenoh)
    add_dependencies(fss_can_matrix_host fss_zenoh)
endif()

# ── Role × language artefact registry ───────────────────────────────────────
# Register (role, language) → built target + the file the host dlopens.  Only
# registered (i.e. actually built) languages enter the product; the host is made
# to depend on every one so a bare `ctest` has them all.
set(_INIT_LANGS "")
set(_CTRL_LANGS "")
set(_DEV_LANGS  "")
macro(_reg role lang target file)
    if(TARGET ${target})
        list(APPEND _${role}_LANGS ${lang})
        set(_${role}_FILE_${lang} "${file}")
        add_dependencies(fss_can_platform_host ${target})
        add_dependencies(fss_can_matrix_host ${target})
    endif()
endmacro()

# Initiators (4): paced TX-write source, ONE fss/time peer (the controller).  sc
# emits a LIVE gp in-proc (flat over a wire); rust/python/fmi emit the flat form.
_reg(INIT sc     fss_can_initiator_paced_systemc "$<TARGET_FILE:fss_can_initiator_paced_systemc>")
_reg(INIT rust   fss_can_initiator_paced_rust    "${FSS_CAN_INITIATOR_PACED_RUST_LIB}")
_reg(INIT python fss_can_initiator_paced_python  "$<TARGET_FILE:fss_can_initiator_paced_python>")
_reg(INIT fmi    fss_can_initiator_paced_fmi     "$<TARGET_FILE:fss_can_initiator_paced_fmi>")

# Controllers (4): queued relay — derive the can::frame, bounded TX-FIFO drained
# per quantum; a 2-peer timing node (fss/time ⇄ init, fss/time/dev ⇄ dev).  sc
# takes the live-gp fast path or the flat path; rust/python read live OR flat at
# the meta-described offsets; fmi wraps a store-and-forward FMU.
_reg(CTRL sc     fss_can_controller_queued_systemc "$<TARGET_FILE:fss_can_controller_queued_systemc>")
_reg(CTRL rust   fss_can_controller_queued_rust    "${FSS_CAN_CONTROLLER_QUEUED_RUST_LIB}")
_reg(CTRL python fss_can_controller_queued_python  "$<TARGET_FILE:fss_can_controller_queued_python>")
_reg(CTRL fmi    fss_can_controller_queued_fmi     "$<TARGET_FILE:fss_can_controller_queued_fmi>")

# Devices (4): paced sink — receive the can::frame, stop at N and cascade teardown
# upstream; ONE fss/time peer (the controller).
_reg(DEV sc     fss_can_target_paced_systemc "$<TARGET_FILE:fss_can_target_paced_systemc>")
_reg(DEV rust   fss_can_target_paced_rust    "${FSS_CAN_TARGET_PACED_RUST_LIB}")
_reg(DEV python fss_can_target_paced_python  "$<TARGET_FILE:fss_can_target_paced_python>")
_reg(DEV fmi    fss_can_target_paced_fmi     "$<TARGET_FILE:fss_can_target_paced_fmi>")

# ── The product (the full 576: every role × language × hop combination) ─────
# No combination is infeasible: a non-C++ controller reading an in-proc LIVE
# carrier just declines the producer's native fast path and reads the carrier at
# its meta-described offsets (the standard's whole point — see
# typeid-crosslang-decision).  Every artefact is driven by path.
foreach(init ${_INIT_LANGS})
  foreach(ctrl ${_CTRL_LANGS})
    foreach(dev ${_DEV_LANGS})
      foreach(h1 ${_HOP_KINDS})
        foreach(h2 ${_HOP_KINDS})
          set(_name platform_can_${h1}_${h2}_${init}_${ctrl}_${dev})
          add_test(NAME ${_name}
              COMMAND fss_can_platform_host
                  --hop1 ${h1}:${_HOP_PLUGIN_${h1}}
                  --hop2 ${h2}:${_HOP_PLUGIN_${h2}}
                  --initiator  ${_INIT_FILE_${init}}
                  --controller ${_CTRL_FILE_${ctrl}}
                  --device     ${_DEV_FILE_${dev}}
                  --frames 16)
          set_tests_properties(${_name} PROPERTIES
              PASS_REGULAR_EXPRESSION "PLATFORM CAN PASS: acked=16/16"
              TIMEOUT 120
              LABELS "platform_matrix")
        endforeach()
      endforeach()
    endforeach()
  endforeach()
endforeach()

# ── The AGENT-MODEL matrix (label "agent_matrix") ────────────────────────────
# The same full product, driven by the Phase-5 data-driven orchestrator
# (matrix_host builds the plan; fss_orchestrate places nodes, execs agents, and
# drives them over the control path) instead of the bespoke reference.  The host
# takes the CONSTRUCTION transport (--inproc), the control BACK-CHANNEL (--shm),
# and the agent binary (--agent-c) explicitly, independent of the data hops,
# since all are intrinsic to an agent rather than to any edge.  Same PASS oracle
# and cross-process transient policy as the reference (run -j6 --repeat until-pass:3).
set(_agent_common --inproc $<TARGET_FILE:fss_inproc>)
if(TARGET fss_shm)
    list(APPEND _agent_common --shm $<TARGET_FILE:fss_shm>)
endif()
# The cross-process launchers exec the generic agent binary (born-with over argv).
if(TARGET fss-agent-c)
    list(APPEND _agent_common --agent-c $<TARGET_FILE:fss-agent-c>)
endif()
foreach(init ${_INIT_LANGS})
  foreach(ctrl ${_CTRL_LANGS})
    foreach(dev ${_DEV_LANGS})
      foreach(h1 ${_HOP_KINDS})
        foreach(h2 ${_HOP_KINDS})
          set(_name agent_can_${h1}_${h2}_${init}_${ctrl}_${dev})
          add_test(NAME ${_name}
              COMMAND fss_can_matrix_host
                  ${_agent_common}
                  --hop1 ${h1}:${_HOP_PLUGIN_${h1}}
                  --hop2 ${h2}:${_HOP_PLUGIN_${h2}}
                  --initiator  ${_INIT_FILE_${init}}
                  --controller ${_CTRL_FILE_${ctrl}}
                  --device     ${_DEV_FILE_${dev}}
                  --frames 16)
          set_tests_properties(${_name} PROPERTIES
              PASS_REGULAR_EXPRESSION "PLATFORM CAN PASS: acked=16/16"
              TIMEOUT 120
              LABELS "agent_matrix")
        endforeach()
      endforeach()
    endforeach()
  endforeach()
endforeach()

# ── Combined single-artefact CAN federation (label "combined") ───────────────
# One artefact builds all three CAN models in ONE SystemC kernel; the two internal
# edges are ordinary in-process FSS edges that take the binding's same-thread fast
# path.  This isolates the FSS carrier cost from the federation/time-sync cost:
# contrast COMBINED PERF with the three-kernel platform_can_inproc_inproc_sc_sc_sc
# number.  Correctness test at the default frame count; the perf run is manual
# (pass --frames N).
if(TARGET fss_can_combined_systemc)
    add_executable(fss_can_combined_host combined_host.c)
    target_link_libraries(fss_can_combined_host PRIVATE
        fss-abi fss-placement ${CMAKE_DL_LIBS})
    target_include_directories(fss_can_combined_host PRIVATE
        $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:fss-config-id,INTERFACE_INCLUDE_DIRECTORIES>)
    set_target_properties(fss_can_combined_host PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON)
    add_dependencies(fss_can_combined_host
        fss_can_combined_systemc fss-sim-id-gen fss-config-id-gen)

    add_test(NAME fss_can_combined
        COMMAND fss_can_combined_host
            --combined $<TARGET_FILE:fss_can_combined_systemc>
            --frames 16)
    set_tests_properties(fss_can_combined PROPERTIES
        PASS_REGULAR_EXPRESSION "PLATFORM CAN COMBINED PASS: acked=16/16"
        TIMEOUT 120
        LABELS "combined")
endif()
