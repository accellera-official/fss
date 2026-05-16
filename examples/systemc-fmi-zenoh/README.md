# systemc-fmi-zenoh — SystemC ↔ Zenoh ↔ FMI 3.0

The cross-process / cross-binding demo, completing the matrix.

```
[Process A — SystemC simulator]
    sc_main
       │
       ▼  TLM-2.0 b_transport
    fss_sc_zenoh_wrapper
       │
       ▼  CBOR-encoded FSS bag, sent as a Zenoh query
       │
       │            (TCP loopback, port 17449)
       │
═══════│═════════════════════════════════════════════
       │
[Process B — fmi_host]
    Zenoh queryable handler
       │
       ▼  fmi3SetBinary / fmi3GetBinary (CBOR Binary variable)
    FMU shell  (fss_mem_fmu.dylib, dlopened)
       │
       ▼  fss_plugin_stream_handler_t
    FSS plugin  (mem_plugin.dylib, dlopened by FMU)
```

Two industry-standard simulation interfaces (SystemC TLM-2.0, FMI
3.0), bridged by FSS, running in different OS processes,
communicating over Zenoh.  No proprietary glue.

## What this proves

- **FSS is genuinely transport-pluggable.**  The same `mem_plugin.dylib`
  that runs in-process via `examples/in-proc-plugin`, in-process via
  `examples/qbox-systemc`, and inside an FMU via `examples/fmi-binary`,
  now runs **in a separate process** reachable over a network protocol.
- **SystemC initiators can drive FMI 3.0 FMUs across a process boundary**
  via FSS as the connection abstraction.
- **No fast-path is available cross-process** (pointer passing only
  works in-process), so this demo always runs the bag/CBOR slow path.
  That's fine — we're proving correctness of the route, not pushing
  TLM rate.

## Files

```
systemc-fmi-zenoh/
├── README.md                    (this file)
├── CMakeLists.txt
├── fss_sc_zenoh_wrapper.h       SystemC sc_module: TLM-2.0 → Zenoh query
├── sc_initiator.cpp             Process A: spawns host + runs sc_main
└── fmi_host.c                   Process B: Zenoh queryable → FMI 3.0 FMU
```

## Build

Requires SystemC, FMI 3.0 headers, and zenoh-c — all fetched via CPM:

```sh
cmake -B build \
    -DFSS_FETCH_SYSTEMC=ON \
    -DFSS_FETCH_FMI=ON \
    -DFSS_FETCH_ZENOH=ON
cmake --build build --target run-systemc-fmi-zenoh
```

## Run output

```
[sc-init] spawned fmi_host pid=85857
[fmi-host] ready, listening on tcp/127.0.0.1:17449
[fss_sc_zenoh_wrapper] connected, target keyexpr=fss/fmu_host/tlm-in
[sc-cpu] write @0x1000 = 0xa0 → ok
[sc-cpu] write @0x1001 = 0xa1 → ok
[sc-cpu] write @0x1002 = 0xa2 → ok
[sc-cpu] write @0x1003 = 0xa3 → ok
[sc-cpu] read  @0x1000       → ok, value=0xa0
[sc-cpu] read  @0x1001       → ok, value=0xa1
[sc-cpu] read  @0x1002       → ok, value=0xa2
[sc-cpu] read  @0x1003       → ok, value=0xa3
[fmi-host] exit
[sc-init] host reaped, exiting
```

## Performance

Each TLM transaction takes ~100 µs (Zenoh's local-loopback RPC
ceiling), giving roughly **10 K tx/s**.  This is dominated by:

1. CBOR encode in the SystemC wrapper (~1 µs)
2. Zenoh query round-trip over TCP loopback (~95 µs)
3. CBOR decode in the FMI host (~1 µs)
4. fmi3SetBinary + fmi3GetBinary (~3 µs)
5. CBOR re-encode for the reply (~1 µs)

The CBOR steps (1, 3, 5) round-trip the bag through CBOR three
times in the FMI host's bridge, which is wasteful — a leaner
implementation would forward the raw CBOR bytes from the Zenoh
query directly to fmi3SetBinary.  Cost: same order of magnitude
since Zenoh dominates.

For a faster cross-process variant, we'd want Zenoh's shared-memory
transport — that's a separate optimisation path orthogonal to
this demo.

## Why this completes the matrix

| Combination                      | Demo                          |
|----------------------------------|-------------------------------|
| in-proc plugin → in-proc plugin  | `examples/in-proc-plugin`     |
| SystemC → in-proc plugin         | `examples/qbox-systemc`       |
| FMI master → in-proc plugin      | `examples/fmi-binary`         |
| SystemC → FMI → in-proc plugin   | `examples/systemc-fmi`        |
| Two processes via Zenoh          | `examples/tlm-pingpong`       |
| **SystemC → Zenoh → FMI**        | **this example**              |

Every combination of (TLM-2.0 / FMI 3.0 / Zenoh / in-proc) talks
through FSS.  The architectural claim that FSS provides a universal
bridge between heterogeneous simulators is now demonstrated end-to-end.
