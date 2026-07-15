# fss_zenoh — network / cross-host implementation of the fss_transport_t vtable
# (fss/transport_abi.h), built on eclipse-zenoh/zenoh-c.  See zenoh.c /
# docs/design/zenoh-transport.md.  Only added when zenoh-c was fetched (the
# parent gates this on TARGET zenohc::lib).

add_library(fss_zenoh MODULE zenoh.c)

target_include_directories(fss_zenoh PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

target_link_libraries(fss_zenoh PUBLIC ${CMAKE_DL_LIBS} fss-abi fss-lang-c-meta zenohc::lib)

set_target_properties(fss_zenoh PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${FSS_TRANSPORT_OUTPUT_DIR}"
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
