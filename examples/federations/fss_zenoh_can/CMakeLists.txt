# fss_zenoh_can — zenoh PUB/SUB one-way test.  Forks a subscriber (listens) and
# a publisher (connects); can::frame carriers cross via z_put → subscriber, the
# immutable / fan-out shape (no reply, no write-back).
# argv[1] = fss_zenoh transport module path.

add_executable(fss_zenoh_can zenoh_can.c)

target_link_libraries(fss_zenoh_can PRIVATE
    ${CMAKE_DL_LIBS}
    fss-abi
    fss-known-carrier-can)   # provides FSS_CAN_ID

set_target_properties(fss_zenoh_can PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)

add_dependencies(fss_zenoh_can fss_zenoh)

add_test(NAME fss_zenoh_can
         COMMAND fss_zenoh_can $<TARGET_FILE:fss_zenoh>)
