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
