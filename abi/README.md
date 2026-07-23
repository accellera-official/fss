# abi

**Status:** Header-only library defining the normative C-linking ABI of FSS.

`include/fss/`:
- `carrier.h` — the canonical fss_carrier_t struct (normative wire shape).
- `endpoint.h` — fss_endpoint_t (artefact-owned: callback + state + bound peer).
- `transport_abi.h` — transport vtable (normative for the binary-loader/dlopen transport family).
- `artefact_abi.h` — entry points an FSS-deployable .dylib exports for binary-loader transports (normative for the dlopen transport family).

CMake target `fss-abi` is INTERFACE — anyone who needs the C ABI links it. Other languages will sit alongside under `reference/languages/<lang>/`.
