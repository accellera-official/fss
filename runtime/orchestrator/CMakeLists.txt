# runtime/orchestrator — ring-3 orchestrator scaffolding + shared transport
# plumbing (NON-NORMATIVE; see orchestrator.h).
#
# Compiled per-consumer via INTERFACE + target_sources (the fss-lang-c-meta
# convention), not a shared library.  Carries the fss-abi + control-protocol
# headers and the fss-sim-id include dir (fss_local_sim builds a sim:: carrier).

add_library(fss-orchestrator INTERFACE)
target_include_directories(fss-orchestrator INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_sources(fss-orchestrator INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/orchestrator.c)
target_link_libraries(fss-orchestrator INTERFACE fss-abi fss-control-protocol fss-lang-c-meta)
if(TARGET fss-sim-id)
    target_link_libraries(fss-orchestrator INTERFACE fss-sim-id)
endif()
if(TARGET fss-control-id)
    target_link_libraries(fss-orchestrator INTERFACE fss-control-id)
endif()
