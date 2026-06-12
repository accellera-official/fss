# fss-artefacts — FSS-WRAPPED, dlopen-loadable artefacts.
#
# Each exports the artefact ABI (fss_create / fss_get_endpoint / fss_destroy)
# and is loaded by a transport's open().  Most wrap an FSS-independent model
# from ../example-models (1-1 where a model exists); fss_minimal_echo is an
# FSS-native test fixture with no standalone model.  See ../README.md for the
# mapping.

if(TARGET fss_inproc)
    add_subdirectory(fss_minimal_echo)
else()
    message(STATUS "examples/fss-artefacts/fss_minimal_echo skipped — fss_inproc not built")
endif()

# Language-neutral CAN controller (can::frame relay) — the platform's bridge.
add_subdirectory(fss_can_controller)

# Python CAN artefacts as dlopen'd artefacts (via the CPython-embedding loader):
# the device, and the faithful initiator + controller.
add_subdirectory(fss_can_target_python)
add_subdirectory(fss_can_initiator_python)   # CAN initiator (sends N flat-TLM TX-writes)
add_subdirectory(fss_can_controller_python)  # CAN controller (flat-TLM -> derive -> can::frame)
add_subdirectory(fss_can_target_paced_python) # time-sync bench: Python device w/ invented clock
add_subdirectory(fss_can_initiator_paced_python)    # time-sync bench: paced Python initiator
add_subdirectory(fss_can_controller_queued_python)  # time-sync bench: bounded-FIFO draining Python controller

# SystemC artefacts: wrap the example-models SystemC TLM building blocks.
if(FSS_FETCH_SYSTEMC OR TARGET systemc)
    add_subdirectory(fss_spi_memory_systemc)      # target (4 KiB RAM)
    add_subdirectory(fss_simple_initiator_systemc)       # minimal initiator
    add_subdirectory(fss_spi_controller_systemc)  # bridge (target in / initiator out)
    add_subdirectory(fss_spi_initiator_systemc)   # heavyweight CCI/DMI initiator
    add_subdirectory(fss_can_target_systemc)      # CAN device (inbound "can_rx")
    add_subdirectory(fss_can_initiator_systemc)   # CAN initiator (sends N TLM TX-writes)
    add_subdirectory(fss_can_controller_systemc)  # CAN controller (TLM write -> derive -> can::frame)
    add_subdirectory(fss_can_initiator_paced_systemc)     # time-sync bench: paced/polling initiator
    add_subdirectory(fss_can_controller_queued_systemc)   # time-sync bench: bounded-FIFO draining controller
    add_subdirectory(fss_can_target_paced_systemc)        # time-sync bench: free-running (heartbeat) device
else()
    message(STATUS "examples/fss-artefacts/fss_*_systemc skipped — set FSS_FETCH_SYSTEMC=ON")
endif()

# Rust cdylib FSS artefacts: CAN rx target + the faithful initiator + controller.
find_program(CARGO_EXE cargo)
if(CARGO_EXE)
    add_subdirectory(fss_can_target_rust)
    add_subdirectory(fss_can_initiator_rust)    # CAN initiator (sends N flat-TLM TX-writes)
    add_subdirectory(fss_can_controller_rust)   # CAN controller (flat-TLM -> derive -> can::frame)
    add_subdirectory(fss_can_target_paced_rust) # time-sync bench: Rust device w/ invented clock
    add_subdirectory(fss_can_initiator_paced_rust)   # time-sync bench: paced/polling Rust initiator
    add_subdirectory(fss_can_controller_queued_rust) # time-sync bench: bounded-FIFO draining Rust controller
else()
    message(STATUS "examples/fss-artefacts/fss_can_{target,initiator,controller}_rust skipped — cargo not found")
endif()

# FSS artefacts wrapping the can_fmi FMUs (need the fmi binding): the can_target
# device, the faithful initiator (wraps can_initiator), and the faithful
# controller (wraps can_controller — queues + emits after a step, time passes).
if(FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR)
    add_subdirectory(fss_can_target_fmi)
    add_subdirectory(fss_can_initiator_fmi)    # CAN initiator (FMU CanTransmit -> flat-TLM TX-write)
    add_subdirectory(fss_can_controller_fmi)   # CAN controller (TLM tx -> FMU step -> can::frame)
    add_subdirectory(fss_can_target_paced_fmi) # time-sync bench: FMI device w/ FMU step-clamp
    add_subdirectory(fss_can_initiator_paced_fmi)    # time-sync bench: paced FMI initiator (source-role)
    add_subdirectory(fss_can_controller_queued_fmi)  # time-sync bench: queued FMI relay (N-peer clock)
else()
    message(STATUS "examples/fss-artefacts/fss_can_{target,initiator,controller}_fmi skipped — set FSS_FETCH_FMI=ON (needs FMI 3.0 + LS-BUS headers)")
endif()
