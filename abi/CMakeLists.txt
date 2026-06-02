# fss-abi — the normative C-linking ABI of FSS, header-only.
#
# include/fss/{carrier,endpoint,transport_abi,artefact_abi}.h:
# the strict C ABI.  Other languages (Rust, ...) sit under
# languages/<lang>/.

add_library(fss-abi INTERFACE)

target_include_directories(fss-abi INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
