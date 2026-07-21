# fss_sc_spi_chain — 3-node SystemC federation: initiator -> controller -> memory.
# Exercises a bridging artefact in the middle (the controller forwards the
# memory-region transaction downstream). Oracle: the initiator's "FEDERATION PASS".

if(NOT (TARGET fss_simple_initiator_systemc AND TARGET fss_spi_controller_systemc
        AND TARGET fss_spi_memory_systemc))
    message(STATUS "fss_sc_spi_chain: skipped — needs the 3 SystemC artefacts")
    return()
endif()
if(NOT TARGET fss_inproc)
    message(STATUS "fss_sc_spi_chain: skipped — fss_inproc not built")
    return()
endif()
if(NOT (FSS_SIM_ID_HEADER_AVAILABLE AND FSS_CONFIG_ID_HEADER_AVAILABLE))
    message(STATUS "fss_sc_spi_chain: skipped — FSS_SIM_ID/FSS_CONFIG_ID headers not generated")
    return()
endif()

add_executable(fss_sc_spi_chain_host federation_chain.c)

target_link_libraries(fss_sc_spi_chain_host PRIVATE fss-abi fss-placement ${CMAKE_DL_LIBS})

target_include_directories(fss_sc_spi_chain_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-config-id,INTERFACE_INCLUDE_DIRECTORIES>)

add_dependencies(fss_sc_spi_chain_host
    fss-sim-id-gen fss-config-id-gen fss_inproc
    fss_spi_memory_systemc fss_spi_controller_systemc fss_simple_initiator_systemc)

enable_testing()

# Same chain (ini -> ctrl -> mem), driven two ways. The host wires whatever
# initiator module it's given; the driver's own output is the oracle.
add_test(NAME fss_sc_spi_chain
         COMMAND $<TARGET_FILE:fss_sc_spi_chain_host>
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_spi_memory_systemc>
                 $<TARGET_FILE:fss_spi_controller_systemc>
                 $<TARGET_FILE:fss_simple_initiator_systemc>
                 target_address=4096)   # config carrier -> reach memory via the bridge
set_tests_properties(fss_sc_spi_chain PROPERTIES
    PASS_REGULAR_EXPRESSION "FEDERATION PASS"
    # Guard against a false pass: if the config carrier failed to set
    # target_address, the initiator drives addr 0x0 (the controller's own
    # register) and would still round-trip — exercising only 2 of 3 hops.
    # Requiring 0x1000 proves the fss/config port took effect and memory was reached.
    FAIL_REGULAR_EXPRESSION "FEDERATION FAIL;addr 0x0,"
    TIMEOUT 30)

# Benchmark federation: drive the same chain with the heavyweight CCI/DMI
# initiator (DMI self-skips across FSS; b_transport traffic forwarded through
# the bridge to memory). Oracle: "SPI BENCHMARK COMPLETE".
if(TARGET fss_spi_initiator_systemc)
    add_test(NAME fss_sc_spi_benchmark
             COMMAND $<TARGET_FILE:fss_sc_spi_chain_host>
                     $<TARGET_FILE:fss_inproc>
                     $<TARGET_FILE:fss_spi_memory_systemc>
                     $<TARGET_FILE:fss_spi_controller_systemc>
                     $<TARGET_FILE:fss_spi_initiator_systemc>
                     n_ops=4)   # config carrier -> a handful of ops, not 1,000,000
    set_tests_properties(fss_sc_spi_benchmark PROPERTIES
        PASS_REGULAR_EXPRESSION "SPI BENCHMARK COMPLETE"
        TIMEOUT 60)
    add_dependencies(fss_sc_spi_chain_host fss_spi_initiator_systemc)
endif()
