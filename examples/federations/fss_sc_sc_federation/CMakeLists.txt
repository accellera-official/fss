# fss_sc_sc_federation — SystemC initiator ↔ SystemC target over FSS in-proc.
#
# Wires fss-artefacts/fss_simple_initiator_systemc (initiator socket) to
# fss-artefacts/fss_spi_memory_systemc (target socket) through the in-proc
# transport plugin.  Pure-C host; the oracle is the initiator DLL's
# "FEDERATION PASS".
#
# Self-skips unless both SystemC artefact modules built, the in-proc transport
# is present, and the generated FSS_SIM_ID header is available.

if(NOT (TARGET fss_simple_initiator_systemc AND TARGET fss_spi_memory_systemc))
    message(STATUS "fss_sc_sc_federation: skipped — needs fss_simple_initiator_systemc + fss_spi_memory_systemc (SystemC + TLM id header)")
    return()
endif()
if(NOT TARGET fss_inproc)
    message(STATUS "fss_sc_sc_federation: skipped — fss_inproc not built")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_sc_sc_federation: skipped — FSS_SIM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

add_executable(fss_sc_federation_host federation.c)

target_link_libraries(fss_sc_federation_host PRIVATE
    fss-abi fss-placement ${CMAKE_DL_LIBS})

# federation.c includes the generated fss/core_protocols/sim.h (FSS_SIM_ID).
target_include_directories(fss_sc_federation_host PRIVATE
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)

add_dependencies(fss_sc_federation_host
    fss-sim-id-gen fss_inproc fss_spi_memory_systemc fss_simple_initiator_systemc)

enable_testing()
add_test(NAME fss_sc_sc_federation
         COMMAND $<TARGET_FILE:fss_sc_federation_host>
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_spi_memory_systemc>
                 $<TARGET_FILE:fss_simple_initiator_systemc>)
set_tests_properties(fss_sc_sc_federation PROPERTIES
    PASS_REGULAR_EXPRESSION "FEDERATION PASS"
    TIMEOUT 30)
