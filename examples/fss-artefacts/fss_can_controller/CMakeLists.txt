# fss_can_controller — language-neutral can::frame relay (the CAN platform's
# bridge node): inbound "tx" (round-trip) → outbound "can_tx" (one-way).
# Plain C, built as a MODULE so any transport can dlopen it via open().

add_library(fss_can_controller MODULE controller.c)

target_link_libraries(fss_can_controller PRIVATE fss-abi)

set_target_properties(fss_can_controller PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
