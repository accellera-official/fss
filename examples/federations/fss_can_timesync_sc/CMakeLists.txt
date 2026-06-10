# fss_can_timesync_sc — the all-SystemC CAN time-sync bench: the paced initiator
# and queued controller (free-running) with fss/time bound both ways, so the two
# kernels exchange time windows and stay within quantum × hops.  Device receives.

if(NOT TARGET fss_inproc OR NOT TARGET fss_can_initiator_paced_systemc
   OR NOT TARGET fss_can_controller_queued_systemc OR NOT TARGET fss_can_target_systemc)
    message(STATUS "examples/federations/fss_can_timesync_sc skipped — needs fss_inproc + the paced/queued SC CAN models")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "examples/federations/fss_can_timesync_sc skipped — FSS_SIM_ID header not generated")
    return()
endif()

add_executable(fss_can_timesync_sc timesync_sc.c)
target_link_libraries(fss_can_timesync_sc PRIVATE ${CMAKE_DL_LIBS} fss-abi)
target_include_directories(fss_can_timesync_sc PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(fss_can_timesync_sc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
add_dependencies(fss_can_timesync_sc
    fss_inproc fss_can_initiator_paced_systemc fss_can_controller_queued_systemc
    fss_can_target_systemc fss-sim-id-gen)

add_test(NAME fss_can_timesync_sc
         COMMAND fss_can_timesync_sc
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_can_initiator_paced_systemc>
                 $<TARGET_FILE:fss_can_controller_queued_systemc>
                 $<TARGET_FILE:fss_can_target_systemc>)
# PASS: all 16 frames delivered under time-sync (the device oracle).  FAIL: any
# node reports its clock skew exceeding the per-hop bound (quantum).  Each node
# prints "FSS TIMESYNC <name>: max_clock_gap=N ns bound=Q ns PASS|FAIL"; the gap
# stays ≤ quantum regardless of run length (without sync it would grow to the
# whole ~160 µs span).
set_tests_properties(fss_can_timesync_sc PROPERTIES
    PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
    FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
    TIMEOUT 60)

# 3-node / 2-hop variant: the controller is a MULTI-ENDPOINT timing node (two
# fss/time peers — initiator + free-running device), one sc_sync_window per peer
# composing via the per-process suspend count (sc_simcontext m_suspend_all_req:
# one driver's unsuspend never releases another's, so m_suspend is the count of
# peers at-bound and the kernel runs only at 0 — the "anding" for free).
#
# While all peers are ACTIVE the skew is tight (1 quantum — init↔ctrl reports
# exactly 1000 ns).  The 3-node bench sets a 32 µs tolerance (FSS_TIMESYNC_BOUND_NS
# in the driver) because a relay sees a BOUNDED transient (≤ ~10 quanta observed
# over 10 runs) at the initiator's detach and in the post-work idle tail — cross-
# thread window-delivery jitter, a small CONSTANT independent of run length (the
# run idles to hundreds of ms of sim; the skew never tracks it).  The assertion
# therefore checks BOUNDED, not runaway; tightening the relay transient is future
# work.
if(TARGET fss_can_target_paced_systemc)
    add_executable(fss_can_timesync3_sc timesync3_sc.c)
    target_link_libraries(fss_can_timesync3_sc PRIVATE ${CMAKE_DL_LIBS} fss-abi)
    target_include_directories(fss_can_timesync3_sc PRIVATE
        $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)
    set_target_properties(fss_can_timesync3_sc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    add_dependencies(fss_can_timesync3_sc
        fss_inproc fss_can_initiator_paced_systemc fss_can_controller_queued_systemc
        fss_can_target_paced_systemc fss-sim-id-gen)

    add_test(NAME fss_can_timesync3_sc
             COMMAND fss_can_timesync3_sc
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_can_initiator_paced_systemc>
                     $<TARGET_FILE:fss_can_controller_queued_systemc>
                     $<TARGET_FILE:fss_can_target_paced_systemc>)
    set_tests_properties(fss_can_timesync3_sc PROPERTIES
        PASS_REGULAR_EXPRESSION "SC CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15"
        FAIL_REGULAR_EXPRESSION "FSS TIMESYNC.*FAIL"
        TIMEOUT 90)
endif()
