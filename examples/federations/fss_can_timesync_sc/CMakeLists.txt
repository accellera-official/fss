# fss_can_timesync_sc — the all-SystemC CAN time-sync bench (3 nodes, 2 hops):
#
#   can_initiator_paced ──TLM──▶ can_controller_queued ──can::frame──▶ can_target_paced
#          └──────── fss/time ───────┘            └──── fss/time ────┘
#
# All three nodes are free-running and time-synced; the controller is a
# MULTI-ENDPOINT timing node (two fss/time peers — initiator + device), one
# sc_sync_window per peer composing via the per-process suspend count
# (sc_simcontext m_suspend_all_req: one driver's unsuspend never releases
# another's, so m_suspend is the count of peers at-bound and the kernel runs only
# at 0 — the "anding" for free, no conjunction).
#
# Teardown is SINK-DRIVEN (no idle tail): the device stops on receiving all 16
# frames and opens its fss/time window; the controller (consumer gone) stops and
# opens its window upstream; the initiator stops.  Sim time ends right at work
# completion (~162 µs), so the skew is measured over WORK only.
#
# Skew: every node ticks at the quantum (a node's skew floor is its own clock
# granularity), so the gap is ~1 quantum almost always; the residual is bounded
# cross-thread window-DELIVERY lag (worst ~8 quanta over 30 runs), a CONSTANT not
# growing with run length.  The driver sets FSS_TIMESYNC_BOUND_NS=16 µs and each
# node asserts BOUNDED (PASS/FAIL line); tightening the delivery-lag residual to a
# strict 1 quantum is future work.

if(NOT TARGET fss_inproc OR NOT TARGET fss_can_initiator_paced_systemc
   OR NOT TARGET fss_can_controller_queued_systemc OR NOT TARGET fss_can_target_paced_systemc)
    message(STATUS "examples/federations/fss_can_timesync_sc skipped — needs fss_inproc + the paced/queued SC CAN models")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/federations/fss_can_timesync_sc skipped — FSS_SIM_ID header not generated")
    return()
endif()

add_executable(fss_can_timesync_sc timesync3_sc.c)
target_link_libraries(fss_can_timesync_sc PRIVATE ${CMAKE_DL_LIBS} fss-abi)
target_include_directories(fss_can_timesync_sc PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_timesync_sc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_timesync_sc
    fss_inproc fss_can_initiator_paced_systemc fss_can_controller_queued_systemc
    fss_can_target_paced_systemc fss-sim-id-gen)

add_test(NAME fss_can_timesync_sc
         COMMAND fss_can_timesync_sc
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_can_initiator_paced_systemc>
                 $<TARGET_FILE:fss_can_controller_queued_systemc>
                 $<TARGET_FILE:fss_can_target_paced_systemc>)
# PASS: all 16 frames delivered under time-sync (the device oracle).  FAIL: any
# node reports clock skew exceeding the federation bound (FSS_TIMESYNC_BOUND_NS,
# set in the driver) — i.e. the skew is BOUNDED, not runaway.
set_tests_properties(fss_can_timesync_sc PROPERTIES
    PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
    FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
    TIMEOUT 60)

# Cross-language variant: the SINK is a time-synced RUST device (its own invented
# clock via fss::TimeSync) instead of the SC one — same driver, same fss/time
# wiring (ctrl/fss/time/dev ↔ rust-dev/fss/time).  Proves a Rust node honours the
# time::window protocol against SC peers and stays within the federation bound,
# and that the Rust sink drives teardown (its detach cascades upstream).
if(TARGET fss_can_target_paced_rust)
    add_test(NAME fss_can_timesync_rust_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     ${FSS_CAN_TARGET_PACED_RUST_LIB})
    set_tests_properties(fss_can_timesync_rust_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_target_paced_rust)
endif()

# Cross-language variant: the SINK is a time-synced PYTHON device (its invented
# clock lives in the python-loader, native C).  Same driver + fss/time wiring.
# Proves a Python node honours the time::window protocol against SC peers.
if(TARGET fss_can_target_paced_python)
    add_test(NAME fss_can_timesync_python_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_paced_python>)
    set_tests_properties(fss_can_timesync_python_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "PYTHON CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_target_paced_python)
endif()

# All-Rust variant: paced initiator + queued controller + paced device — all Rust.
# Proves three Rust nodes time-sync together with no SC kernel in the federation.
if(TARGET fss_can_initiator_paced_rust AND TARGET fss_can_controller_queued_rust AND TARGET fss_can_target_paced_rust)
    add_test(NAME fss_can_timesync_rust
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     ${FSS_CAN_INITIATOR_PACED_RUST_LIB}
                     ${FSS_CAN_CONTROLLER_QUEUED_RUST_LIB}
                     ${FSS_CAN_TARGET_PACED_RUST_LIB})
    set_tests_properties(fss_can_timesync_rust PROPERTIES
        PASS_REGULAR_EXPRESSION "RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_initiator_paced_rust fss_can_controller_queued_rust)
endif()

# Mixed variant: a Rust RELAY (the controller) between SC source and SC sink.  The
# real cross-language test of the multi-peer "anding" outside SC — the Rust
# controller has TWO fss/time peers (SC initiator + SC device) and forwards
# can::frames between SC nodes.  Oracle is the SC device.
if(TARGET fss_can_controller_queued_rust)
    add_test(NAME fss_can_timesync_rust_relay_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     ${FSS_CAN_CONTROLLER_QUEUED_RUST_LIB}
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync_rust_relay_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_controller_queued_rust)
endif()

# Mixed variant: a Rust SOURCE (the paced initiator) driving an SC relay + SC sink.
# Proves a Rust producer paces + back-pressures (Status readback) against an SC
# controller over the flat-TLM round-trip, and time-syncs as the upstream peer.
if(TARGET fss_can_initiator_paced_rust)
    add_test(NAME fss_can_timesync_rust_src_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     ${FSS_CAN_INITIATOR_PACED_RUST_LIB}
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync_rust_src_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_initiator_paced_rust)
endif()

# All-Python variant: paced initiator + queued controller + paced device — all Python.
# Proves three Python nodes (each with an invented clock in the loader) time-sync
# together with no SC kernel in the federation.
if(TARGET fss_can_initiator_paced_python AND TARGET fss_can_controller_queued_python AND TARGET fss_can_target_paced_python)
    add_test(NAME fss_can_timesync_python
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_python>
                     $<TARGET_FILE:fss_can_controller_queued_python>
                     $<TARGET_FILE:fss_can_target_paced_python>)
    set_tests_properties(fss_can_timesync_python PROPERTIES
        PASS_REGULAR_EXPRESSION "PYTHON CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_initiator_paced_python fss_can_controller_queued_python)
endif()

# Mixed variant: a Python RELAY (the queued controller) between SC source and SC sink.
# Proves a Python controller answers SC initiator READ polls (free-space back-pressure)
# and forwards can::frames between SC nodes under time-sync.  Oracle is the SC device.
if(TARGET fss_can_controller_queued_python)
    add_test(NAME fss_can_timesync_python_relay_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_python>
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync_python_relay_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_controller_queued_python)
endif()

# Mixed variant: a Python SOURCE (the paced initiator) driving an SC relay + SC sink.
# Proves a Python producer paces correctly against an SC controller and time-syncs
# as the upstream peer.  Oracle is the SC device.
if(TARGET fss_can_initiator_paced_python)
    add_test(NAME fss_can_timesync_python_src_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_python>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync_python_src_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_initiator_paced_python)
endif()

# Cross-language variant: the SINK is a time-synced FMI device — its clock thread
# steps the can_target FMU with a CAPPED dt (the FMU step clamp) to honour the
# window.  Same driver + fss/time wiring.  Proves FMI honours the window vs SC.
if(TARGET fss_can_target_paced_fmi)
    add_test(NAME fss_can_timesync_fmi_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_paced_fmi>)
    set_tests_properties(fss_can_timesync_fmi_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "FMI CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_target_paced_fmi)
endif()

# All-FMI variant: FMI paced initiator + FMI queued controller + FMI paced device.
# Proves three FMI nodes time-sync with no SC/Rust/Python in the federation.
if(TARGET fss_can_initiator_paced_fmi AND TARGET fss_can_controller_queued_fmi AND TARGET fss_can_target_paced_fmi)
    add_test(NAME fss_can_timesync_fmi
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_fmi>
                     $<TARGET_FILE:fss_can_controller_queued_fmi>
                     $<TARGET_FILE:fss_can_target_paced_fmi>)
    set_tests_properties(fss_can_timesync_fmi PROPERTIES
        PASS_REGULAR_EXPRESSION "FMI CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_initiator_paced_fmi fss_can_controller_queued_fmi)
endif()

# Mixed: FMI queued controller as relay between SC initiator + SC device.
# Proves the FMI relay answers SC READ polls and forwards can::frames under time-sync.
if(TARGET fss_can_controller_queued_fmi)
    add_test(NAME fss_can_timesync_fmi_relay_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_fmi>
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync_fmi_relay_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_controller_queued_fmi)
endif()

# Mixed: FMI paced initiator as source driving SC queued controller + SC device.
# Proves an FMI source paces correctly against an SC controller under time-sync.
if(TARGET fss_can_initiator_paced_fmi)
    add_test(NAME fss_can_timesync_fmi_src_sc
             COMMAND fss_can_timesync_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_fmi>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync_fmi_src_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 60)
    add_dependencies(fss_can_timesync_sc fss_can_initiator_paced_fmi)
endif()
