# core_protocols/bind — fss::bind control carrier.
#
# Two parts:
#  - bind.jsonnet (committed) — carrier shape definition.
#  - bind.h (generated)      — FSS_BIND_ID emitted from the Jsonnet composition
#    by tools/fss_compile.py, includable as fss/core_protocols/bind.h.

find_program(JSONNET_EXE jsonnet)
find_program(PYTHON3_EXE python3)
if(JSONNET_EXE AND PYTHON3_EXE)
    set(_bind_shape ${CMAKE_SOURCE_DIR}/core_protocols/bind/bind.jsonnet)
    set(_gen_dir    ${CMAKE_CURRENT_BINARY_DIR}/gen/fss/core_protocols)
    set(_gen_hdr    ${_gen_dir}/bind.h)
    add_custom_command(
        OUTPUT ${_gen_hdr}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_gen_dir}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tools/fss_compile.py
                --emit-c-header FSS_BIND ${_bind_shape} ${_gen_hdr}
        DEPENDS ${_bind_shape} ${CMAKE_SOURCE_DIR}/tools/fss_compile.py
        COMMENT "Generating FSS_BIND_ID from bind.jsonnet"
        VERBATIM)
    add_custom_target(fss-bind-id-gen DEPENDS ${_gen_hdr})

    add_library(fss-bind-id INTERFACE)
    add_dependencies(fss-bind-id fss-bind-id-gen)
    target_include_directories(fss-bind-id INTERFACE ${CMAKE_CURRENT_BINARY_DIR}/gen)

    # Signal availability to consumers.
    set(FSS_BIND_ID_HEADER_AVAILABLE ON CACHE INTERNAL "bind.h is generated")
else()
    message(STATUS "core_protocols/bind: jsonnet/python3 not found — FSS_BIND_ID not generated")
endif()
