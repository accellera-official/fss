# runtime/model-loaders/cdylib — the C/SystemC/Rust model loader.
#
# Trivial: delegates to the in-proc construction transport (the model is an
# artefact-ABI DLL).  Compiled per-consumer via INTERFACE + target_sources.

add_library(fss-model-cdylib INTERFACE)
target_include_directories(fss-model-cdylib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_sources(fss-model-cdylib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/model_cdylib.c)
target_link_libraries(fss-model-cdylib INTERFACE fss-agent-core)
