# examples/can_systemc — clean, FSS-independent SystemC CAN target + initiator.
#
# The SystemC member of the CAN-target corpus (alongside FMI, Python, Rust).
# Pure SystemC, no FSS, no CCI.

if(NOT TARGET SystemC::systemc)
    find_package(SystemCLanguage CONFIG QUIET)
endif()

if(NOT TARGET SystemC::systemc)
    message(STATUS "examples/can_systemc skipped — SystemC not found (set FSS_FETCH_SYSTEMC=ON)")
    return()
endif()

add_executable(sc_can_demo sc_main.cpp)
target_include_directories(sc_can_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sc_can_demo PRIVATE SystemC::systemc)

add_test(NAME can_systemc_roundtrip COMMAND sc_can_demo)
