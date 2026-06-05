# harness_sc_only — pure SystemC TLM-2.0 throughput benchmark.
#
# Stand-alone build:
#   cmake -B build -DFSS_FETCH_SYSTEMC=ON
#   cmake --build build
#   ./build/harness_sc_only          # 1 M ops
#   ./build/harness_sc_only 500000   # 500 K ops

cmake_minimum_required(VERSION 3.20)

if(NOT PROJECT_NAME)
    project(harness_sc_only LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
    endif()

    option(FSS_FETCH_SYSTEMC "Fetch Accellera SystemC and CCI via CPM" OFF)
    if(FSS_FETCH_SYSTEMC)
        include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/get_cpm.cmake)
        CPMAddPackage(
            NAME       systemc
            GITHUB_REPOSITORY accellera-official/systemc
            GIT_TAG    main
            OPTIONS    "ENABLE_PHASE_CALLBACKS_TRACING OFF"
                       "BUILD_SOURCE_DOCUMENTATION OFF"
        )
        CPMAddPackage(
            NAME       cci
            GITHUB_REPOSITORY accellera-official/cci
            GIT_TAG    main
            OPTIONS    "SYSTEMCCCI_BUILD_TESTS OFF"
                       "BUILD_SOURCE_DOCUMENTATION OFF"
        )
    endif()
endif()

# ------------------------------------------------------------------
# Require SystemC and CCI (provided by root or stand-alone fetch above)
# ------------------------------------------------------------------
if(NOT TARGET SystemC::systemc)
    find_package(SystemCLanguage CONFIG QUIET)
    if(NOT SystemCLanguage_FOUND)
        find_package(SystemC QUIET)
    endif()
endif()

if(NOT TARGET SystemC::systemc)
    message(STATUS "harness_sc_only: SystemC not found; skipping "
                   "(set FSS_FETCH_SYSTEMC=ON or install SystemC)")
    return()
endif()

if(NOT TARGET SystemC::cci)
    find_package(SystemCCCI CONFIG QUIET)
endif()

if(NOT TARGET SystemC::cci)
    message(STATUS "harness_sc_only: SystemC CCI not found; skipping "
                   "(set FSS_FETCH_SYSTEMC=ON or install SystemCCCI)")
    return()
endif()

# ------------------------------------------------------------------
# Target
# ------------------------------------------------------------------
add_executable(harness_sc_only
    top.cpp
    harness.cpp
    ../sc_initiator/initiator.cpp
    ../sc_spi_controller/spi_controller.cpp
    ../sc_spi_memory/spi_memory.cpp
)
target_include_directories(harness_sc_only PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../sc_initiator
    ${CMAKE_CURRENT_SOURCE_DIR}/../sc_spi_controller
    ${CMAKE_CURRENT_SOURCE_DIR}/../sc_spi_memory
)
target_link_libraries(harness_sc_only PRIVATE SystemC::systemc SystemC::cci)

add_custom_target(run-sc-only
    COMMAND $<TARGET_FILE:harness_sc_only>
    DEPENDS harness_sc_only
    USES_TERMINAL
    COMMENT "Running harness_sc_only pure-SystemC TLM benchmark")
