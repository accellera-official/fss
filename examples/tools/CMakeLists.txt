# tools — drive or measure a single artefact (not multi-component federations).
#
#   fss_load_probe   host driver: loads one FSS artefact and drives carriers
#                    through it (also the smoke test for fss_spi_memory_systemc).
#   transport_bench  send-latency micro-benchmark for the transport plugins.

if(TARGET fss_inproc)
    add_subdirectory(fss_load_probe)   # self-skips further on SystemC / generated headers
    add_subdirectory(transport_bench)  # self-skips further on fss_shm / fss_minimal_echo
else()
    message(STATUS "examples/tools/fss_load_probe skipped — fss_inproc not built")
    message(STATUS "examples/tools/transport_bench skipped — fss_inproc not built")
endif()
