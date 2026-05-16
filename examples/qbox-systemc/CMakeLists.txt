# qbox-systemc — SystemC sc_module wrapping an FSS plugin.

# Fetch SystemC via CPM if requested.
if(FSS_FETCH_SYSTEMC)
    CPMAddPackage(
        NAME       systemc
        GITHUB_REPOSITORY accellera-official/systemc
        GIT_TAG    main
        OPTIONS    "ENABLE_PHASE_CALLBACKS_TRACING OFF"
                   "BUILD_SOURCE_DOCUMENTATION OFF"
    )
    if(NOT systemc_ADDED)
        message(WARNING "qbox-systemc: SystemC fetch failed; skipping")
        return()
    endif()
endif()

if(NOT TARGET SystemC::systemc)
    # Try a system install as a fallback (Accellera install names it
    # SystemC::systemc).
    find_package(SystemC QUIET)
    if(NOT SystemC_FOUND)
        message(STATUS "qbox-systemc: SystemC not available; skipping example build")
        return()
    endif()
endif()

# The wrapper itself — pure header.
add_library(fss_sc_wrapper INTERFACE)
target_include_directories(fss_sc_wrapper INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_sc_wrapper INTERFACE
    fss-runtime-c
    SystemC::systemc
)

# Test bench using the wrapper to host the mem_plugin from
# in-proc-plugin.
add_executable(fss_sc_testbench testbench.cpp)
target_link_libraries(fss_sc_testbench PRIVATE
    fss_sc_wrapper
    ${CMAKE_DL_LIBS}
)

# Run target — depends on mem_plugin from the in-proc example.
add_custom_target(run-systemc
    COMMAND $<TARGET_FILE:fss_sc_testbench>
            $<TARGET_FILE:fss_mem_plugin>
    DEPENDS fss_sc_testbench fss_mem_plugin
    USES_TERMINAL
    COMMENT "Running SystemC + FSS plugin demo")
