# Examples

Organised into four buckets by role:

| bucket | what lives here |
|---|---|
| [`example-models/`](example-models) | **FSS-independent** models, devices, and harnesses — ordinary SystemC / FMI / Python / Rust that builds and runs on its own. The corpus an FSS artefact later wraps. |
| [`fss-artefacts/`](fss-artefacts) | **FSS-wrapped** artefacts: dlopen-loadable plugins exporting the artefact ABI (`fss_create` / `fss_get_endpoint` / `fss_destroy`). Mostly thin wrappers around an `example-models/` model. |
| [`federations/`](federations) | Assemble **≥ 2 components** into a running system over a transport. |
| [`tools/`](tools) | Drive or measure a **single** artefact (a host probe, a benchmark). |

The split mirrors the layering: a *model* knows nothing of FSS; an *artefact*
wraps a model for FSS; a *federation* wires artefacts together; a *tool*
exercises one artefact.

## Model ↔ artefact mapping

An artefact wraps a model. The correspondence is intentionally **not** 1-1
everywhere — there are clean models with no artefact yet (they exist so future
federations can be built against them), and one FSS-native artefact with no
standalone model:

| `example-models/` model | `fss-artefacts/` wrapper | note |
|---|---|---|
| `spi_memory_systemc` | `fss_spi_memory_systemc` | SystemC TLM target (4 KiB RAM) |
| `simple_initiator_systemc` | `fss_simple_initiator_systemc` | minimal TLM initiator (write+read 0xDEADBEEF) |
| `spi_controller_systemc` | `fss_spi_controller_systemc` | bridge: target endpoint "in", initiator endpoint "out" |
| `spi_initiator_systemc` | `fss_spi_initiator_systemc` | heavyweight CCI/DMI benchmark initiator |
| `can_fmi` (`can_target` FMU) | `fss_can_target_fmi` | wraps the FMU via the FMI binding |
| `can_rust` (behaviour) | `fss_can_target_rust` | Rust `cdylib` CAN target via the Rust binding |
| `can_python` (behaviour) | — (cross-process) | Python can't be `dlopen`'d; joins as an SHM receiver via the Python binding (`fss_can_shm_to_python`) |
| — | `fss_minimal_echo` | **FSS-native** test fixture; no standalone model |
| `can_systemc` | — | CAN target awaiting a federation to wrap it |

## example-models — the CAN corpus (one shape, four languages)

The same **CAN target** appears in four languages, each in its own idiom,
**none aware of the others** (no shared code). That is the point: it lets us
build different *federations* later by writing FSS adapters that map each to a
common carrier — and it stress-tests whether the atom/protocol model
generalises across genuinely independent implementations.

Common CAN frame shape (each language re-declares it): `id` (11/29-bit, stored
as 32-bit), `dlc` (0..8), `data` (up to 8 bytes). Every target presents the
same observable behaviour and each self-test sends 16 frames (id `0x100`, first
payload byte = an incrementing counter), checking `received=16, last_id=0x100,
last_byte0=15`.

| Directory | Language | How "CAN" | Standalone test |
|---|---|---|---|
| `can_fmi/` | FMI 3.0 | **real FMI-LS-BUS** CanTransmit ops over binary vars + Tx/Rx clocks | `can_fmi_roundtrip` |
| `can_systemc/` | SystemC | standard TLM-2.0 `b_transport` (address=id, data=payload, length=dlc) | `can_systemc_roundtrip` |
| `can_python/` | Python | `CanFrame` / `CanTarget` dataclasses | `can_python` |
| `can_rust/` | Rust | `CanFrame` / `CanTarget` structs | `can_rust` |

The FMI one is the most faithful (actual LS-BUS wire convention); the other
three invent a deliberately CAN-like structure, enough to federate against.

## example-models — SystemC TLM building blocks

| Directory | Role | What |
|---|---|---|
| `spi_initiator_systemc/` | initiator | TLM-2.0 initiator: `b_transport` + DMI benchmark |
| `simple_initiator_systemc/` | initiator | minimal initiator: one write + read-back (federation oracle) |
| `spi_controller_systemc/` | target+initiator | pass-through SPI bridge |
| `spi_memory_systemc/` | target | 4 KiB SystemC TLM memory with DMI |

(These model directories have no standalone CMake target; their sources
are compiled directly by their FSS artefacts.)

## federations

| Directory | What | Test |
|---|---|---|
| `fss_inproc_multinode/` | two echo artefacts, independent routing over in-proc | `fss_inproc_multinode` |
| `fss_shm_can/` | two processes exchanging `can::frame`s over the SHM transport | `fss_shm_can` |
| `fss_sc_sc_federation/` | SystemC initiator ↔ SystemC target over in-proc (Path-1 live gp) | `fss_sc_sc_federation` |
| `fss_sc_spi_chain/` | 3-node chain: initiator → controller (bridge) → memory, over in-proc | `fss_sc_spi_chain` (minimal driver), `fss_sc_spi_benchmark` (heavyweight driver) |
| `fss_can_inproc_to_rust/` | C host → in-proc → **Rust** CAN target artefact (16 frames) | `fss_can_inproc_to_rust` |
| `fss_can_shm_to_python/` | forked sender → **SHM** → **Python** CAN receiver (C reader thread → Python callback) | `fss_can_shm_to_python` |

## tools

| Directory | What |
|---|---|
| `fss_load_probe/` | host driver: loads one artefact and drives carriers through it (also the smoke test `fss_spi_memory_systemc_load`). A driver, **not** a model. |
| `transport_bench/` | send-latency micro-benchmark for the transport plugins (inproc vs shm). Not a ctest. |

## Build

```sh
cmake -B build -DFSS_BUILD_EXAMPLES=ON   # fetches SystemC, CCI, FMI + LS-BUS
cmake --build build
ctest --test-dir build --output-on-failure
```

`-DFSS_BUILD_EXAMPLES=ON` auto-enables the SystemC and FMI fetches. Each example
skips cleanly if its toolchain is absent (SystemC / FMI headers / `python3` /
`cargo`).
