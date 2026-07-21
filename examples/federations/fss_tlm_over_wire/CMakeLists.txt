# fss_tlm_over_wire — a real TLM b_transport across a process boundary over
# zenoh, with the txn::Data pointer payload inlined by the generic serializer.
# Child loads the SystemC memory artefact (via in-proc) and bridges its target
# endpoint to a zenoh queryable; parent sends flat TLM wire carriers (write then
# read) and asserts the read returns the written bytes.
# argv = <fss_zenoh> <fss_inproc> <memory-dylib>.

add_executable(fss_tlm_over_wire tlm_over_wire.c)

target_link_libraries(fss_tlm_over_wire PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi fss-placement
    fss-known-carrier-tlm        # FSS_TLM_ID / FSS_TLM_META
    fss-sim-id)                  # FSS_SIM_ID

set_target_properties(fss_tlm_over_wire PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

add_dependencies(fss_tlm_over_wire fss_zenoh fss_inproc fss_spi_memory_systemc)

add_test(NAME fss_tlm_over_wire
         COMMAND fss_tlm_over_wire
                 $<TARGET_FILE:fss_zenoh>
                 $<TARGET_FILE:fss_inproc>
                 $<TARGET_FILE:fss_spi_memory_systemc>)
