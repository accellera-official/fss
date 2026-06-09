# fss_roundtrip — transport-agnostic request/reply test.  One test binary, run
# over each cross-process round-trip transport, proving the return-path
# contract (status + in-place write-back crosses the boundary).
# argv = <module> <creator-cfg> <attacher-cfg> <peer-locator>.

add_executable(fss_roundtrip roundtrip.c)

target_link_libraries(fss_roundtrip PRIVATE ${CMAKE_DL_LIBS} fss-abi)

set_target_properties(fss_roundtrip PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

# SHM reply-ring: the "-rr" config selects the synchronous request/reply mode.
add_dependencies(fss_roundtrip fss_shm)
add_test(NAME fss_roundtrip_shm
         COMMAND fss_roundtrip $<TARGET_FILE:fss_shm>
                 "create-rr:rttest" "attach-rr:rttest" "rttest/ep")

# Zenoh query/reply: the receiver (creator) LISTENS on a loopback endpoint and
# the sender (attacher) CONNECTS to it, so the two same-host peers rendezvous
# deterministically (multicast discovery is disabled when an endpoint is given).
# Both join the same key prefix.  Only when fss_zenoh was built.
if(TARGET fss_zenoh)
    add_dependencies(fss_roundtrip fss_zenoh)
    add_test(NAME fss_roundtrip_zenoh
             COMMAND fss_roundtrip $<TARGET_FILE:fss_zenoh>
                     "key=fss/rt;listen=tcp/127.0.0.1:17789"
                     "key=fss/rt;connect=tcp/127.0.0.1:17789"
                     "fss/rt")
endif()
