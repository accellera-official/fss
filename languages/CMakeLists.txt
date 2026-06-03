# languages/ — per-language FSS runtime bindings.
#
# A language binding is the carrier-agnostic glue that lets a model in a given
# language be an FSS node: represent fss_carrier / fss_endpoint, register a
# receive callback, and bind/send carriers.  It is independent of any specific
# carrier (those typed accessors live with each carrier under bindings/<lang>/)
# and of any specific transport.

add_subdirectory(systemc-tlm)   # C++ / SystemC-TLM binding (artefact wrapper + the
                                # Path-B meta resolver it consumes; defines
                                # fss_systemc_tlm_add_module).

add_subdirectory(fmi)       # FMI 3.0 Co-Simulation binding: turns an FMI-LS-BUS
                            # CAN-receiver Network FMU into an FSS artefact endpoint.
                            # Self-skips if FMI headers are not fetched.

# Future bindings (Rust, Python, …) are demand-driven: each lands with the
# first federation that crosses into that language, written against the real
# ABI rather than guessed ahead of need.  (C needs no binding — the ABI *is*
# C; a C model includes the abi/ headers directly.)
