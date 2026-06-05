# fss_shm_can — 2-process CAN test for the SHM transport.  Forks a sender and
# a receiver that share ONLY the SHM segment + named sems created by the
# transport; can::frame carriers really cross the process boundary.
# argv[1] = fss_shm transport module path.

add_executable(fss_shm_can shm_can.c)

target_link_libraries(fss_shm_can PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi
    fss-known-carrier-can)   # provides FSS_CAN_ID (fss/known_carriers/can_id.h)

set_target_properties(fss_shm_can PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

# The test dlopens fss_shm at runtime (passed as $<TARGET_FILE:fss_shm>); spell
# out the dependency so the module is built before the test runs.
add_dependencies(fss_shm_can fss_shm)

add_test(NAME fss_shm_can
         COMMAND fss_shm_can $<TARGET_FILE:fss_shm>)
