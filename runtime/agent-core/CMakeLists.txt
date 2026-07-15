# runtime/agent-core — the generic agent (NON-NORMATIVE; see agent_core.h).
#
# Compiled per-consumer via INTERFACE + target_sources.  The one per-language
# seam is the model-loader vtable; agent-core knows only that.  Links the
# orchestrator (shared plumbing + taps) and the control protocol.

add_library(fss-agent-core INTERFACE)
target_include_directories(fss-agent-core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_sources(fss-agent-core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/agent_core.c)
target_link_libraries(fss-agent-core INTERFACE fss-abi fss-control-protocol fss-orchestrator)
# The suffix of a dlopen'd transport MODULE plugin, so the agent can resolve a
# transport NAME to libfss_<name><suffix> (".so" even on macOS for MODULE libs).
target_compile_definitions(fss-agent-core INTERFACE
    FSS_MODULE_SUFFIX="${CMAKE_SHARED_MODULE_SUFFIX}")
