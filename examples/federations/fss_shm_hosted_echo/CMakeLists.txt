# fss_shm_hosted_echo — Phase-1 smoke test: shm's universal set_sink hosts an
# artefact (fss_minimal_echo) in-process via placement and a carrier round-trips
# to it.  argv[1] = fss_shm module, argv[2] = fss_minimal_echo module.

add_executable(fss_shm_hosted_echo shm_hosted_echo.c)

target_link_libraries(fss_shm_hosted_echo PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi fss-placement)

set_target_properties(fss_shm_hosted_echo PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

add_dependencies(fss_shm_hosted_echo fss_shm fss_minimal_echo)

add_test(NAME fss_shm_hosted_echo
         COMMAND fss_shm_hosted_echo
                 $<TARGET_FILE:fss_shm>
                 $<TARGET_FILE:fss_minimal_echo>)
