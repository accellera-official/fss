# fss_can_shm_to_python — cross-language CAN federation over the SHM transport.
# Python is the receiver (it can't be a dlopen'd artefact): it creates the SHM
# channel and registers a Python sink; a forked sender pushes 16 can::frames.
# Exercises a C transport reader thread calling back into Python (ctypes + GIL).

find_program(PYTHON3_EXE python3)
if(PYTHON3_EXE AND TARGET fss_shm)
    enable_testing()
    add_test(NAME fss_can_shm_to_python
             COMMAND ${PYTHON3_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/federation.py
                     $<TARGET_FILE:fss_shm>)
    set_tests_properties(fss_can_shm_to_python PROPERTIES
        PASS_REGULAR_EXPRESSION "PYTHON CAN TARGET PASS"
        TIMEOUT 30)
else()
    message(STATUS "examples/federations/fss_can_shm_to_python skipped — needs python3 + fss_shm")
endif()
