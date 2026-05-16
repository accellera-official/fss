# tlm-pingpong — TLM bus over Zenoh.
#
# Fetches eclipse-zenoh-c via CPM (requires a Rust toolchain — zenoh
# is built in Rust).  Builds three executables:
#
#   fss_pp_root   — orchestrator: spawns cpu0 & mem0, wires them up
#   fss_pp_cpu0   — initiator (issues TLM transactions)
#   fss_pp_mem0   — target (a tiny memory)
#
# All three share zenoh_helpers.c which provides the small Zenoh
# transport runtime (session open, retained-bag publish, queryable
# register, query issue, manifest discovery).

if(NOT FSS_FETCH_ZENOH)
    return()
endif()

# Fetch zenoh-c.  Pinned to a recent tag.
CPMAddPackage(
    NAME       zenohc
    GITHUB_REPOSITORY eclipse-zenoh/zenoh-c
    GIT_TAG    1.5.0
    OPTIONS    "ZENOHC_BUILD_WITH_LOGGER_AUTOINIT OFF"
               "ZENOHC_BUILD_WITH_SHARED_MEMORY OFF"
               "ZENOHC_BUILD_WITH_UNSTABLE_API ON"
)

if(NOT zenohc_ADDED)
    message(WARNING "tlm-pingpong: zenoh-c fetch failed; skipping")
    return()
endif()

# zenoh-c installs a CMake target `zenohc::lib` (shared) and
# `zenohc::static` (static); we use the shared one.
if(NOT TARGET zenohc::lib)
    message(WARNING "tlm-pingpong: zenohc::lib target not present; skipping")
    return()
endif()

# Helper library shared by all three executables.
add_library(fss_pp_zenoh STATIC zenoh_helpers.c)
target_include_directories(fss_pp_zenoh PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_pp_zenoh PUBLIC fss-runtime-c zenohc::lib)

add_executable(fss_pp_root  root.c)
target_link_libraries(fss_pp_root  PRIVATE fss_pp_zenoh)

add_executable(fss_pp_cpu0  cpu0_main.c)
target_link_libraries(fss_pp_cpu0  PRIVATE fss_pp_zenoh)

add_executable(fss_pp_mem0  mem0_main.c)
target_link_libraries(fss_pp_mem0  PRIVATE fss_pp_zenoh)

add_custom_target(run-zenoh
    COMMAND $<TARGET_FILE:fss_pp_root>
            $<TARGET_FILE:fss_pp_cpu0>
            $<TARGET_FILE:fss_pp_mem0>
    DEPENDS fss_pp_root fss_pp_cpu0 fss_pp_mem0
    USES_TERMINAL
    COMMENT "Running tlm-pingpong over Zenoh")
