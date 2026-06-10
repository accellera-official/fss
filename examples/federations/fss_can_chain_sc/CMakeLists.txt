# fss_can_chain_sc — the faithful all-SystemC CAN chain over in-proc:
# can_initiator -(TLM TX-write)-> can_controller -(can::frame)-> can_target.
# Proves the controller's TLM->can::frame derive + the live-gp fast path.

if(NOT TARGET fss_inproc OR NOT TARGET fss_can_initiator_systemc
   OR NOT TARGET fss_can_controller_systemc OR NOT TARGET fss_can_target_systemc)
    message(STATUS "examples/federations/fss_can_chain_sc skipped — needs fss_inproc + the SC CAN initiator/controller/target")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/federations/fss_can_chain_sc skipped — FSS_SIM_ID header not generated")
    return()
endif()

add_executable(fss_can_chain_sc chain_sc.c)
target_link_libraries(fss_can_chain_sc PRIVATE ${CMAKE_DL_LIBS} fss-abi)
target_include_directories(fss_can_chain_sc PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_chain_sc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_chain_sc
    fss_inproc fss_can_initiator_systemc fss_can_controller_systemc
    fss_can_target_systemc fss-sim-id-gen)

add_test(NAME fss_can_chain_sc
         COMMAND fss_can_chain_sc
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_can_initiator_systemc>
                 $<TARGET_FILE:fss_can_controller_systemc>
                 $<TARGET_FILE:fss_can_target_systemc>)
set_tests_properties(fss_can_chain_sc PROPERTIES
    PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
    TIMEOUT 60)

# The time-sync bench's models over the same generic driver (functional check, no
# fss/time yet): the paced/polling initiator fills the queued controller's bounded
# TX FIFO, which drains to the SC device on its own clock.  Proves the queue +
# free-space poll + free-running drain deliver all frames (oracle unchanged) and
# that simulated time is now dominated by communication, not setup.
if(TARGET fss_can_initiator_paced_systemc AND TARGET fss_can_controller_queued_systemc
   AND TARGET fss_can_target_systemc)
    add_test(NAME fss_can_timesync_sc_functional
             COMMAND fss_can_chain_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_systemc>)
    set_tests_properties(fss_can_timesync_sc_functional PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        TIMEOUT 60)
    add_dependencies(fss_can_chain_sc
        fss_can_initiator_paced_systemc fss_can_controller_queued_systemc)
endif()

# The faithful chain, all Rust, over in-proc — the same generic driver with the
# Rust initiator/controller/target.  Proves the Rust binding's outbound + start
# hook drive a real federation and the flat-TLM derive (FSS_TLM_FLAT) round-trips.
if(TARGET fss_can_initiator_rust AND TARGET fss_can_controller_rust
   AND TARGET fss_can_target_rust)
    add_test(NAME fss_can_chain_rust
             COMMAND fss_can_chain_sc
                     $<TARGET_FILE:fss_inproc>
                     ${FSS_CAN_INITIATOR_RUST_LIB}
                     ${FSS_CAN_CONTROLLER_RUST_LIB}
                     ${FSS_CAN_TARGET_RUST_LIB})
    set_tests_properties(fss_can_chain_rust PROPERTIES
        PASS_REGULAR_EXPRESSION "RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        TIMEOUT 60)
    add_dependencies(fss_can_chain_sc
        fss_can_initiator_rust fss_can_controller_rust fss_can_target_rust)
endif()

# The faithful chain, all Python, over in-proc — three Python-loader artefacts
# (initiator/controller/device) sharing one embedded interpreter.  Proves the
# loader's outbound + start hook + the flat-TLM derive in Python.
if(TARGET fss_can_initiator_python AND TARGET fss_can_controller_python
   AND TARGET fss_can_target_python)
    add_test(NAME fss_can_chain_python
             COMMAND fss_can_chain_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_python>
                     $<TARGET_FILE:fss_can_controller_python>
                     $<TARGET_FILE:fss_can_target_python>)
    set_tests_properties(fss_can_chain_python PROPERTIES
        PASS_REGULAR_EXPRESSION "PYTHON CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        TIMEOUT 60)
    add_dependencies(fss_can_chain_sc
        fss_can_initiator_python fss_can_controller_python fss_can_target_python)
endif()

# The faithful FMI initiator (wraps the can_initiator FMU) into the SC controller
# + SC device.  Proves the FMI binding's get_binary/get_clock frame-harvest and
# the FMU-CanTransmit → flat-TLM mapping interoperate with the rest.  (There is
# no natural CAN-controller FMU — a controller is a pure translate — so the FMI
# controller is deferred; the SC controller stands in here.)
if(TARGET fss_can_initiator_fmi AND TARGET fss_can_controller_systemc
   AND TARGET fss_can_target_systemc)
    add_test(NAME fss_can_chain_fmi
             COMMAND fss_can_chain_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_fmi>
                     $<TARGET_FILE:fss_can_controller_systemc>
                     $<TARGET_FILE:fss_can_target_systemc>)
    set_tests_properties(fss_can_chain_fmi PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        TIMEOUT 60)
    add_dependencies(fss_can_chain_sc fss_can_initiator_fmi)
endif()

# The FMI controller (wraps the can_controller FMU: queues a transmit request and
# emits the frame after a step — time passes) between an SC initiator and device.
# Proves a LIVE C++ gp flows in-proc into a non-C++ controller (read via the meta,
# no fast path) and the store-and-forward FMU derive.
if(TARGET fss_can_initiator_systemc AND TARGET fss_can_controller_fmi
   AND TARGET fss_can_target_systemc)
    add_test(NAME fss_can_chain_fmi_ctrl
             COMMAND fss_can_chain_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_systemc>
                     $<TARGET_FILE:fss_can_controller_fmi>
                     $<TARGET_FILE:fss_can_target_systemc>)
    set_tests_properties(fss_can_chain_fmi_ctrl PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        TIMEOUT 60)
    add_dependencies(fss_can_chain_sc fss_can_controller_fmi)
endif()
