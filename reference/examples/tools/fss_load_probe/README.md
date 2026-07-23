# fss_load_probe

Generic host-program demo of the in-process FSS transport.

Loads any FSS-deployable artefact `.dylib` (a module that exports the
`fss/artefact_abi.h` entry points), opens it via
`fss_inproc_transport_create()`, resolves an endpoint named `"socket"`,
self-binds it, and exercises a TLM-shaped write/read round-trip to
verify the ABI works end-to-end.

Doubles as the smoke test for `fss_spi_memory_systemc` — registered in
`reference/examples/fss_spi_memory_systemc/CMakeLists.txt` as ctest
`fss_spi_memory_systemc_load`.

## Run directly

```sh
./build/examples/fss_load_probe/fss_load_probe \
    ./build/examples/fss_spi_memory_systemc/fss_spi_memory_systemc.dylib
```

Prints `[OK] <path>` on success.
