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

# SystemC artefacts: wrap example-models/spi_memory_systemc and a minimal initiator.
if(FSS_FETCH_SYSTEMC OR TARGET systemc)
    add_subdirectory(fss_spi_memory_systemc)
    add_subdirectory(fss_initiator_systemc)
else()
    message(STATUS "examples/fss-artefacts/fss_spi_memory_systemc skipped — set FSS_FETCH_SYSTEMC=ON")
    message(STATUS "examples/fss-artefacts/fss_initiator_systemc skipped — set FSS_FETCH_SYSTEMC=ON")
endif()

# FSS artefact wrapping the can_fmi can_target FMU (needs the fmi binding).
if(FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR)
    add_subdirectory(fss_can_target_fmi)
else()
    message(STATUS "examples/fss-artefacts/fss_can_target_fmi skipped — set FSS_FETCH_FMI=ON (needs FMI 3.0 + LS-BUS headers)")
endif()
