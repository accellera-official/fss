# fss_roundtrip — transport-agnostic request/reply test.  One test binary, run
# over each cross-process round-trip transport, proving the return-path
# contract (status + in-place write-back crosses the boundary).
# argv = <module> <creator-cfg> <attacher-cfg> <channel-name>.  The creator/
# attacher split is now the per-role SESSION config plus the channel() owner
# flag; the channel is opened round-trip by name.

add_executable(fss_roundtrip roundtrip.c)

target_link_libraries(fss_roundtrip PRIVATE ${CMAKE_DL_LIBS} fss-abi)

set_target_properties(fss_roundtrip PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

# SHM reply-ring: round_trip=1 channel selects the synchronous request/reply
# medium.  Empty session config both sides; the channel name is the segment name.
add_dependencies(fss_roundtrip fss_shm)
add_test(NAME fss_roundtrip_shm
         COMMAND fss_roundtrip $<TARGET_FILE:fss_shm> "" "" "rttest")

# Zenoh query/reply: the receiver (creator) LISTENS on a loopback endpoint and
# the sender (attacher) CONNECTS to it, so the two same-host peers rendezvous
# deterministically (multicast discovery is disabled when an endpoint is given).
# Both join the same key (the channel name).  Only when fss_zenoh was built.
if(TARGET fss_zenoh)
    add_dependencies(fss_roundtrip fss_zenoh)
    add_test(NAME fss_roundtrip_zenoh
             COMMAND fss_roundtrip $<TARGET_FILE:fss_zenoh>
                     "listen=tcp/127.0.0.1:17789"
                     "connect=tcp/127.0.0.1:17789"
                     "fss/rt")
endif()
