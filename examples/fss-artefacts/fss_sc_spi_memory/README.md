# fss_sc_spi_memory

FSS-binding form of the `sc_spi_memory` model (see
`../../example-models/sc_spi_memory/`).

Built as a `.dylib` that statically embeds its own SystemC and CCI kernels.
The host `dlopen`s it `RTLD_LOCAL` and calls `fss_create` / `fss_destroy` /
`fss_get_endpoint` from `<fss/artefact_abi.h>`.  See
`languages/systemc-tlm/` for the binding machinery.

## Build & test

```sh
cmake -S . -B build -DFSS_FETCH_SYSTEMC=ON -DFSS_FETCH_CCI=ON
cmake --build build --target fss_sc_spi_memory fss_load_probe
ctest --test-dir build -R fss_sc_spi_memory_load --output-on-failure
```
