cmake_minimum_required(VERSION 3.20)

project(fss
    VERSION       0.1.0
    LANGUAGES     C CXX
    DESCRIPTION   "Federated Simulation Standard — reference implementations & examples"
    HOMEPAGE_URL  "https://github.com/fss-standard"
)

# ----------------------------------------------------------------------------
# Build options
# ----------------------------------------------------------------------------

option(FSS_BUILD_EXAMPLES   "Build example projects"                      ON)
option(FSS_BUILD_DOCS       "Render markdown spec/design via pandoc"     OFF)
option(FSS_BUILD_SLIDES     "Render Marp slide deck to PDF/HTML"         OFF)

# Fetch heavy third-party dependencies on demand.  All default OFF so
# `cmake -B build` is fast for users who only want the in-proc demo.
option(FSS_FETCH_SYSTEMC    "Fetch Accellera SystemC via CPM"            OFF)
option(FSS_FETCH_QBOX       "Fetch qbox via CPM"                         OFF)
option(FSS_FETCH_FMI        "Fetch FMI 3.0 headers via CPM"              OFF)
option(FSS_FETCH_ZENOH      "Fetch eclipse-zenoh-c via CPM"              OFF)
option(FSS_FETCH_TINYCBOR   "Fetch tinycbor via CPM"                     ON)

# ----------------------------------------------------------------------------
# CPM bootstrap
# ----------------------------------------------------------------------------

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/get_cpm.cmake)

# ----------------------------------------------------------------------------
# Compiler / global settings
# ----------------------------------------------------------------------------

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# ----------------------------------------------------------------------------
# Subprojects
# ----------------------------------------------------------------------------

add_subdirectory(fss-runtime-c)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/fss-gen-typed-c/CMakeLists.txt)
    add_subdirectory(fss-gen-typed-c)
endif()

if(FSS_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/CMakeLists.txt)
    add_subdirectory(benchmarks)
endif()

if(FSS_BUILD_DOCS)
    add_subdirectory(docs)
endif()

if(FSS_BUILD_SLIDES)
    add_subdirectory(slides)
endif()

# ----------------------------------------------------------------------------
# Configure summary
# ----------------------------------------------------------------------------

message(STATUS "")
message(STATUS "FSS configuration summary")
message(STATUS "  CMAKE_BUILD_TYPE       : ${CMAKE_BUILD_TYPE}")
message(STATUS "  FSS_BUILD_EXAMPLES     : ${FSS_BUILD_EXAMPLES}")
message(STATUS "  FSS_BUILD_DOCS         : ${FSS_BUILD_DOCS}")
message(STATUS "  FSS_BUILD_SLIDES       : ${FSS_BUILD_SLIDES}")
message(STATUS "  FSS_FETCH_SYSTEMC      : ${FSS_FETCH_SYSTEMC}")
message(STATUS "  FSS_FETCH_QBOX         : ${FSS_FETCH_QBOX}")
message(STATUS "  FSS_FETCH_FMI          : ${FSS_FETCH_FMI}")
message(STATUS "  FSS_FETCH_ZENOH        : ${FSS_FETCH_ZENOH}")
message(STATUS "  FSS_FETCH_TINYCBOR     : ${FSS_FETCH_TINYCBOR}")
message(STATUS "")
