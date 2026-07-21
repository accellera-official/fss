# fss_tlm_over_shm — a real TLM b_transport across a process boundary over SHM,
# with the txn::Data pointer payload inlined by the generic serializer (the SHM
# counterpart of fss_tlm_over_wire).  Child loads the SystemC memory artefact
# (via in-proc) and bridges its target endpoint to the SHM round-trip sink;
# parent sends flat TLM carriers (write then read) and asserts the read returns
# the written bytes.  argv = <fss_shm> <fss_inproc> <memory-dylib>.

add_executable(fss_tlm_over_shm tlm_over_shm.c)

target_link_libraries(fss_tlm_over_shm PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi fss-placement
    fss-known-carrier-tlm        # FSS_TLM_ID / FSS_TLM_META
    fss-sim-id)                  # FSS_SIM_ID

set_target_properties(fss_tlm_over_shm PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

add_dependencies(fss_tlm_over_shm fss_shm fss_inproc fss_spi_memory_systemc)

add_test(NAME fss_tlm_over_shm
         COMMAND fss_tlm_over_shm
                 $<TARGET_FILE:fss_shm>
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_spi_memory_systemc>)
