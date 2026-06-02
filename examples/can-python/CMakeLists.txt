# examples/can-python — clean, FSS-independent CAN target in Python.

find_program(PYTHON3_EXE python3)
if(PYTHON3_EXE)
    add_test(NAME can_python
             COMMAND ${PYTHON3_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/can_target.py --selftest)
else()
    message(STATUS "examples/can-python skipped — python3 not found")
endif()
