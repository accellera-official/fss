# Active examples.

add_subdirectory(harness_sc_only)

if(TARGET fss_inproc)
    add_subdirectory(fss_echo)
    add_subdirectory(fss_inproc_multinode)
    add_subdirectory(fss_load_probe)
else()
    message(STATUS "examples/fss_echo skipped — fss_inproc not built")
    message(STATUS "examples/fss_inproc_multinode skipped — fss_inproc not built")
    message(STATUS "examples/fss_load_probe skipped — fss_inproc not built")
endif()

if(TARGET fss_shm AND TARGET fss-known-carrier-can)
    add_subdirectory(fss_shm_can)
else()
    message(STATUS "examples/fss_shm_can skipped — needs fss_shm + fss-known-carrier-can (jsonnet/python3)")
endif()

if(TARGET fss_inproc AND TARGET fss_shm AND TARGET fss_echo)
    add_subdirectory(transport_bench)
else()
    message(STATUS "examples/transport_bench skipped — needs fss_inproc + fss_shm + fss_echo")
endif()

if(FSS_FETCH_SYSTEMC OR TARGET systemc)
    add_subdirectory(fss_sc_spi_memory)
    add_subdirectory(fss_sc_initiator)
    # Federation must be added AFTER the two artefact modules it wires together
    # (it gates on TARGET fss_sc_initiator / fss_sc_spi_memory).
    add_subdirectory(fss_sc_sc_federation)
else()
    message(STATUS "examples/fss_sc_spi_memory skipped — set FSS_FETCH_SYSTEMC=ON to enable")
    message(STATUS "examples/fss_sc_initiator skipped — set FSS_FETCH_SYSTEMC=ON to enable")
    message(STATUS "examples/fss_sc_sc_federation skipped — set FSS_FETCH_SYSTEMC=ON to enable")
endif()

# Clean, FSS-independent CAN corpus: the same CAN shape (id + payload) in
# four languages, none aware of the others.  An FSS federation wires them
# together later; each must run standalone first.  Naming: can-<lang>/.
#   can-fmi/     FMI 3.0 / LS-BUS CAN (initiator + target + importer harness)
#   can-systemc/ SystemC CAN (initiator + target + sc_main harness)
#   can-python/  Python CAN target + self-test
#   can-rust/    Rust CAN target crate + self-test
if(FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR)
    add_subdirectory(can-fmi)
    add_subdirectory(can-fmi-fss)   # FSS artefact wrapping can_target FMU (fmi binding)
else()
    message(STATUS "examples/can-fmi skipped — set FSS_FETCH_FMI=ON (needs FMI 3.0 + LS-BUS headers)")
    message(STATUS "examples/can-fmi-fss skipped — set FSS_FETCH_FMI=ON (needs FMI 3.0 + LS-BUS headers)")
endif()

add_subdirectory(can-systemc)  # self-skips if SystemC absent
add_subdirectory(can-python)   # self-skips if python3 absent
add_subdirectory(can-rust)     # self-skips if cargo absent
