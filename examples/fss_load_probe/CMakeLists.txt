# fss_load_probe — host-program demo of the in-proc transport.  Loads any
# FSS artefact .dylib, drives the carrier-based flow (bind + sim/Started/Stopped),
# and exercises the three receive paths plus reject.  Doubles as the smoke test
# for fss_sc_spi_memory (ctest: fss_sc_spi_memory_load).

# load_probe.cpp includes the generated fss/known_carriers/tlm_id.h,
# fss/core_protocols/bind.h and fss/core_protocols/sim.h; it builds a real
# tlm_generic_payload for the Path-1 cast test, so needs all generated headers.
if(NOT FSS_TLM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_load_probe skipped — FSS_TLM_ID header not generated (needs jsonnet + python3)")
    return()
endif()
if(NOT FSS_BIND_ID_HEADER_AVAILABLE)
    message(STATUS "fss_load_probe skipped — FSS_BIND_ID header not generated (needs jsonnet + python3)")
    return()
endif()
if(NOT FSS_SIM_ID_HEADER_AVAILABLE)
    message(STATUS "fss_load_probe skipped — FSS_SIM_ID header not generated (needs jsonnet + python3)")
    return()
endif()

if(NOT TARGET SystemC::systemc)
    find_package(SystemCLanguage CONFIG QUIET)
endif()
if(NOT TARGET SystemC::systemc)
    message(STATUS "fss_load_probe skipped — SystemC not found (set FSS_FETCH_SYSTEMC=ON)")
    return()
endif()

# Entry point is sc_main (SystemC owns main); the probe never calls sc_start.
add_executable(fss_load_probe load_probe.cpp)

target_link_libraries(fss_load_probe PRIVATE
    fss_inproc fss-known-carrier-tlm SystemC::systemc)

target_include_directories(fss_load_probe PRIVATE
    $<TARGET_PROPERTY:fss-bind-id,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:fss-sim-id,INTERFACE_INCLUDE_DIRECTORIES>)

add_dependencies(fss_load_probe fss-tlm-id-gen fss-bind-id-gen fss-sim-id-gen)

set_target_properties(fss_load_probe PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON)
