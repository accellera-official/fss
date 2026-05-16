# Top-level examples switchboard.  Each subdirectory has its own
# CMakeLists.txt that declares its dependencies; we only descend into
# one if its dependencies are available.

add_subdirectory(in-proc-plugin)

if(FSS_FETCH_ZENOH)
    add_subdirectory(tlm-pingpong)
else()
    message(STATUS "examples/tlm-pingpong skipped — set FSS_FETCH_ZENOH=ON to enable")
endif()

if(FSS_FETCH_SYSTEMC OR FSS_FETCH_QBOX)
    add_subdirectory(qbox-systemc)
else()
    message(STATUS "examples/qbox-systemc skipped — set FSS_FETCH_SYSTEMC=ON to enable")
endif()

if(FSS_FETCH_FMI)
    add_subdirectory(fmi-binary)
else()
    message(STATUS "examples/fmi-binary skipped — set FSS_FETCH_FMI=ON to enable")
endif()

if(FSS_FETCH_FMI AND (FSS_FETCH_SYSTEMC OR FSS_FETCH_QBOX))
    add_subdirectory(systemc-fmi)
else()
    message(STATUS "examples/systemc-fmi skipped — needs FSS_FETCH_SYSTEMC=ON AND FSS_FETCH_FMI=ON")
endif()

if(FSS_FETCH_FMI AND (FSS_FETCH_SYSTEMC OR FSS_FETCH_QBOX) AND FSS_FETCH_ZENOH)
    add_subdirectory(systemc-fmi-zenoh)
else()
    message(STATUS "examples/systemc-fmi-zenoh skipped — needs SYSTEMC + FMI + ZENOH")
endif()
