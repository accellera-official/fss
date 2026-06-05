# harness_sc_only

Pure SystemC TLM-2.0 throughput benchmark: `sc_initiator` → `sc_spi_controller`
→ `sc_spi_memory`. No external dependencies beyond SystemC 2.3+. This is the
speed-of-light baseline — no serialisation, no ABI crossing — against which the
FMI and FSS harnesses are compared. The op count defaults to 1 M and is
overridden by the first CLI argument.

## Build

```sh
cmake -B build -DFSS_FETCH_SYSTEMC=ON
cmake --build build
./build/harness_sc_only           # 1 M ops
./build/harness_sc_only 10000
```
