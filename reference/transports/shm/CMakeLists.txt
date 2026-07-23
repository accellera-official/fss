# fss_shm — cross-process shared-memory implementation of the fss_transport_t
# vtable (fss/transport_abi.h).  Bridges to a peer process over a POSIX SHM
# segment + named-semaphore doorbell.  See shm.c / docs/design/shm-transport.md.

add_library(fss_shm MODULE shm.c)

target_include_directories(fss_shm PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

# fss-lang-c-meta: the carrier-agnostic wire serialiser (fss/c/wire.h) + meta
# resolver — used to inline pointer (fss:local-ptr) payloads across the boundary.
target_link_libraries(fss_shm PUBLIC ${CMAKE_DL_LIBS} fss-abi fss-lang-c-meta)

# macOS: shm_open / mmap / sem_open / pthread all live in libSystem — no extra
# link flags (proven by the spike).  Linux needs pthread (and historically rt
# for shm_open); link them only there.
if(NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(fss_shm PUBLIC Threads::Threads rt)
endif()

set_target_properties(fss_shm PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${FSS_TRANSPORT_OUTPUT_DIR}"
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
