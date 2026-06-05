# fss-artefacts — FSS-WRAPPED, dlopen-loadable artefacts.
#
# Each exports the artefact ABI (fss_create / fss_get_endpoint / fss_destroy)
# and is loaded by a transport's open().  Most wrap an FSS-independent model
# from ../example-models (1-1 where a model exists); fss_echo is an FSS-native
# test fixture with no standalone model.  See ../README.md for the mapping.

if(TARGET fss_inproc)
    add_subdirectory(fss_echo)
else()
    message(STATUS "examples/fss-artefacts/fss_echo skipped — fss_inproc not built")
endif()

# SystemC artefacts: wrap example-models/sc_spi_memory and a minimal initiator.
if(FSS_FETCH_SYSTEMC OR TARGET systemc)
    add_subdirectory(fss_sc_spi_memory)
    add_subdirectory(fss_sc_initiator)
else()
    message(STATUS "examples/fss-artefacts/fss_sc_spi_memory skipped — set FSS_FETCH_SYSTEMC=ON")
    message(STATUS "examples/fss-artefacts/fss_sc_initiator skipped — set FSS_FETCH_SYSTEMC=ON")
endif()

# FSS artefact wrapping the can-fmi can_target FMU (needs the fmi binding).
if(FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR)
    add_subdirectory(can-fmi-fss)
else()
    message(STATUS "examples/fss-artefacts/can-fmi-fss skipped — set FSS_FETCH_FMI=ON (needs FMI 3.0 + LS-BUS headers)")
endif()
