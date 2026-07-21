# fss_inproc_multinode — pure-C host proving multi-artefact routing through
# the inproc transport plugin.  argv[1]=transport module, argv[2]=echo module.

add_executable(fss_inproc_multinode multinode.c)

target_link_libraries(fss_inproc_multinode PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi fss-placement)

set_target_properties(fss_inproc_multinode PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

# The test dlopens fss_inproc and fss_minimal_echo; the target-file genexprs create the
# build dependency automatically, but spell it out so the modules are always up
# to date when the test runs.
add_dependencies(fss_inproc_multinode fss_inproc fss_minimal_echo)

enable_testing()
add_test(NAME fss_inproc_multinode
         COMMAND fss_inproc_multinode
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_minimal_echo>)
