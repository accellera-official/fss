# languages/ — per-language FSS runtime bindings.
#
# A language binding is the carrier-agnostic glue that lets a model in a given
# language be an FSS node: represent fss_carrier / fss_endpoint, register a
# receive callback, and bind/send carriers.  It is independent of any specific
# carrier (those typed accessors live with each carrier under bindings/<lang>/)
# and of any specific transport.

add_subdirectory(systemc)   # C++ / SystemC binding (artefact wrapper + the
                            # Path-B meta resolver it consumes; defines
                            # fss_systemc_add_module).

# Future bindings (Rust, Python, FMI/FMU, …) are demand-driven: each lands
# with the first federation that crosses into that language, written against
# the real ABI rather than guessed ahead of need.  (C needs no binding — the
# ABI *is* C; a C model includes the abi/ headers directly.)
