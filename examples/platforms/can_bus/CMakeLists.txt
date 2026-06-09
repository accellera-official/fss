# examples/platforms/can_bus — the FULL CAN-bus platform matrix.
#
#   initiator ──(hop1: round-trip)──▶ CAN controller ──(hop2: one-way)──▶ CAN device
#
# The platform is FAITHFUL: an initiator emits TLM TX register-WRITEs, a
# controller DERIVES the can::frame, a device receives it.  Each of the three
# roles exists in several languages, joined by a transport per hop.  This file
# enumerates the whole product
#       initiator × controller × device × hop1 × hop2
# and emits one ctest per VIABLE combination (test name
# platform_can_<h1>_<h2>_<init>_<ctrl>_<dev>, label "platform_matrix"), gating on
# (a) which artefacts were actually built and (b) the one carrier infeasibility:
# a live C++ generic payload (init=sc over an in-proc hop1) cannot be consumed by
# a non-C++ controller, which only reads the flat form — see
# typeid-crosslang-decision.  Everything else composes (the host drives any
# artefact by path).

if(NOT TARGET fss_inproc)
    message(STATUS "examples/platforms/can_bus skipped — fss_inproc not built")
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
add_dependencies(fss_can_platform_host fss_inproc fss-sim-id-gen)

# Transport (hop) axis: a kind is offered only if its plugin was built; the host
# forks per cross-process hop (shm/zenoh) via the universal open().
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
    endif()
endmacro()

# Initiators (4): emit a TLM TX-write.  sc emits a LIVE gp in-proc (flat over a
# wire); rust/python/fmi emit the flat form always.
_reg(INIT sc     fss_can_initiator_systemc "$<TARGET_FILE:fss_can_initiator_systemc>")
_reg(INIT rust   fss_can_initiator_rust    "${FSS_CAN_INITIATOR_RUST_LIB}")
_reg(INIT python fss_can_initiator_python  "$<TARGET_FILE:fss_can_initiator_python>")
_reg(INIT fmi    fss_can_initiator_fmi     "$<TARGET_FILE:fss_can_initiator_fmi>")

# Controllers (3): derive the can::frame.  sc takes the live-gp fast path or the
# flat path; rust/python read the flat form only.  (No FMI controller — a CAN
# controller is a pure translate with no natural FMU; see Phase E.)
_reg(CTRL sc     fss_can_controller_systemc "$<TARGET_FILE:fss_can_controller_systemc>")
_reg(CTRL rust   fss_can_controller_rust    "${FSS_CAN_CONTROLLER_RUST_LIB}")
_reg(CTRL python fss_can_controller_python  "$<TARGET_FILE:fss_can_controller_python>")

# Devices (4): receive the can::frame (inline + meta — every hop carries it).
_reg(DEV sc     fss_can_target_systemc "$<TARGET_FILE:fss_can_target_systemc>")
_reg(DEV rust   fss_can_target_rust    "${FSS_CAN_TARGET_RUST_LIB}")
_reg(DEV python fss_can_target_python  "$<TARGET_FILE:fss_can_target_python>")
_reg(DEV fmi    fss_can_target_fmi     "$<TARGET_FILE:fss_can_target_fmi>")

# ── The product ─────────────────────────────────────────────────────────────
foreach(init ${_INIT_LANGS})
  foreach(ctrl ${_CTRL_LANGS})
    foreach(dev ${_DEV_LANGS})
      foreach(h1 ${_HOP_KINDS})
        foreach(h2 ${_HOP_KINDS})
          # The one infeasibility: a live C++ gp (init=sc, in-proc hop1) into a
          # non-C++ controller.  Over a wire it is flattened first, so feasible.
          if(init STREQUAL "sc" AND NOT ctrl STREQUAL "sc" AND h1 STREQUAL "inproc")
            continue()
          endif()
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
              TIMEOUT 60
              LABELS "platform_matrix")
        endforeach()
      endforeach()
    endforeach()
  endforeach()
endforeach()
