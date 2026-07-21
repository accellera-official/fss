# fss_inproc_bus — R4 multipoint test for the in-process transport: one
# initiator fans out to N one-way targets on a single channel (the identity ->
# broadcast-shim transition), and a round-trip channel refuses a 2nd target (D4).
# argv[1] = fss_inproc module.

add_executable(fss_inproc_bus inproc_bus.c)

target_link_libraries(fss_inproc_bus PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi)

set_target_properties(fss_inproc_bus PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

add_dependencies(fss_inproc_bus fss_inproc)

add_test(NAME fss_inproc_bus
         COMMAND fss_inproc_bus $<TARGET_FILE:fss_inproc>)
