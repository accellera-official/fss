# systemc-fmi — SystemC TLM-2.0 driving an FMI 3.0 FMU via FSS

```
SystemC initiator
      │
      ▼  TLM-2.0 b_transport
fss_sc_fmi_wrapper                (this example)
      │
      ▼  FSS bag (CBOR) via fmi3SetBinary / fmi3GetBinary
FMU shell                         (fss_mem_fmu.dylib)
      │
      ▼  FSS plugin C ABI
FSS plugin                        (mem_plugin.dylib)
```

The wrapper bridges TLM-2.0 (SystemC's bus-modelling protocol) and
FMI 3.0 (the Modelica Association's model-exchange standard).  FSS
sits between them as the connection abstraction, with the bag
mechanism carrying transactions and the fast-path probe collapsing
the chain when both ends are co-located in the same process.

## What this proves

- **FMI 3.0 FMUs can be hosted inside a SystemC simulation.**  The
  wrapper presents a TLM-2.0 target socket; the SystemC initiator
  sees a normal TLM peer.  Internally the wrapper drives the FMU
  through standard FMI 3.0 entry points — no FMU modification.
- **Two independent industry standards (SystemC TLM-2.0 and FMI 3.0)
  bridged by FSS** without rewriting either.  The bag mechanism is
  the bridge.
- **Performance is essentially native.**  When fast-path is
  available, b_transport reduces to one indirect call into the
  plugin (bypassing FMI on the hot path).  ~27 ns/call in
  benchmarks — comparable to native SystemC TLM-2.0 (25.7 ns).

## Files

```
systemc-fmi/
├── README.md                   (this file)
├── CMakeLists.txt
├── fss_sc_fmi_wrapper.h        SystemC sc_module wrapping an FMU via FSS
└── testbench.cpp               sc_main + tiny_initiator
```

## Build & run

```
cmake -B build -DFSS_FETCH_SYSTEMC=ON -DFSS_FETCH_FMI=ON
cmake --build build --target run-systemc-fmi
```

Expected output (truncated):
```
[fss_sc_fmi_wrapper] fast path enabled (handler=0x104390f00 ctx=0xbfec00000)
[sc-cpu] write @0x1000 = 0xa0 → ok
...
[sc-cpu] read  @0x1003       → ok, value=0xa3
```

## What gets re-used

The wrapper itself doesn't have its own plugin — it loads the
existing `fss_mem_fmu.dylib` (from `examples/fmi-binary`) which
itself loads the existing `mem_plugin.dylib` (from
`examples/in-proc-plugin`).  Three layers, all glued together with
FSS bags + the fast-path probe.

## Performance

Full picture (1-byte TLM transactions, M-series Apple silicon):

| Configuration                          | ns/call | calls/s   |
|----------------------------------------|--------:|----------:|
| Native TLM-2.0 (no FSS)                |    25.7 | 38.8 M/s  |
| SystemC + FSS wrapper (fast path)      |    25.9 | 38.5 M/s  |
| **SystemC → FMI → FSS plugin** (fast)  |  **27** | **37 M/s** |
| SystemC → FMI → FSS plugin (slow CBOR) |   3 941 | 0.25 M/s  |

The 89× speedup from slow→fast path comes from negotiating once at
init: the wrapper sends a probe through FMI's Binary variables, the
plugin replies with its direct handler fnptr, and from then on
b_transport calls go straight to the plugin.  FMI's `Binary`
variables (and CBOR encode/decode) are out of the data path.

## How the probe flows through three layers

```
1. fss_sc_fmi_wrapper builds a probe bag at construction:
       qname: "fss-community:fast-path/probe-in-proc-tlm"

2. Encode CBOR.  Call fmi3SetBinary(VR_TLM_IN, cbor_bytes).

3. FMU shell decodes the CBOR bag.  Calls plugin's stream-handler
   with the decoded bag.

4. Plugin sees the probe qname.  Replies with
       qname: "fss-community:fast-path/in-proc-tlm-handle"
       fields: handler=&on_tlm_direct, ctx=&mem_state

5. FMU shell encodes the response bag as CBOR, stashes it.

6. Wrapper calls fmi3GetBinary(VR_TLM_OUT, &cbor_bytes).
   Decodes the CBOR.  Extracts handler+ctx.

7. Wrapper installs delegate.  fmi3SetBinary/GetBinary won't be
   called again on the hot path.

8. Subsequent b_transport calls become:
       fast_path_(ctx, &txn)   ← one indirect call straight to
                                  plugin's on_tlm_direct
```

The plugin's `mem_state` pointer is valid because all three layers
(SystemC, FMU shell, plugin) live in the same process.  Cross-process
FMI users would have to fall back to the slow path, but in-process
co-simulation gets near-native speed.

## Why this matters

In a real virtual-platform integration:

- **SystemC** is typically the primary simulator (CPU + bus + native
  peripherals).
- **FMI 3.0 FMUs** ship from third parties for things SystemC isn't
  great at — physical models, power-domain simulators, sensor
  models, control loops from MATLAB/Simulink.
- **Without FSS**, integrating the two requires writing a custom
  TLM-to-FMI bridge for every project.
- **With FSS**, the bridge is one wrapper class plus an automatic
  fast-path negotiation.  Any FSS-aware FMU plugs into any FSS-aware
  SystemC simulation.
