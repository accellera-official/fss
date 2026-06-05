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
| `sc_spi_memory` | `fss_sc_spi_memory` | SystemC TLM target (4 KiB RAM) |
| `sc_min_initiator` | `fss_sc_initiator` | minimal TLM initiator (write+read 0xDEADBEEF) |
| `can-fmi` (`can_target` FMU) | `can-fmi-fss` | wraps the FMU via the FMI binding |
| — | `fss_echo` | **FSS-native** test fixture; no standalone model |
| `sc_initiator` | — | heavyweight CCI/DMI benchmark; not yet wrapped |
| `sc_spi_controller` | — | pass-through SPI bridge; not yet wrapped |
| `can-systemc`, `can-python`, `can-rust` | — | CAN targets awaiting a federation to wrap them |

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
| `can-fmi/` | FMI 3.0 | **real FMI-LS-BUS** CanTransmit ops over binary vars + Tx/Rx clocks | `can_fmi_roundtrip` |
| `can-systemc/` | SystemC | standard TLM-2.0 `b_transport` (address=id, data=payload, length=dlc) | `can_systemc_roundtrip` |
| `can-python/` | Python | `CanFrame` / `CanTarget` dataclasses | `can_python` |
| `can-rust/` | Rust | `CanFrame` / `CanTarget` structs | `can_rust` |

The FMI one is the most faithful (actual LS-BUS wire convention); the other
three invent a deliberately CAN-like structure, enough to federate against.

## example-models — SystemC TLM building blocks

| Directory | Role | What |
|---|---|---|
| `sc_initiator/` | initiator | TLM-2.0 initiator: `b_transport` + DMI benchmark |
| `sc_min_initiator/` | initiator | minimal initiator: one write + read-back (federation oracle) |
| `sc_spi_controller/` | target+initiator | pass-through SPI bridge |
| `sc_spi_memory/` | target | 4 KiB SystemC TLM memory with DMI |
| `harness_sc_only/` | harness | `sc_initiator` → `sc_spi_controller` → `sc_spi_memory`; pure SystemC, no FSS |

(The `sc_*` model directories have no standalone CMake target; their sources
are compiled directly by the harness and by their FSS artefacts.)

## federations

| Directory | What | Test |
|---|---|---|
| `fss_inproc_multinode/` | two echo artefacts, independent routing over in-proc | `fss_inproc_multinode` |
| `fss_shm_can/` | two processes exchanging `can::frame`s over the SHM transport | `fss_shm_can` |
| `fss_sc_sc_federation/` | SystemC initiator ↔ SystemC target over in-proc (Path-1 live gp) | `fss_sc_sc_federation` |

## tools

| Directory | What |
|---|---|
| `fss_load_probe/` | host driver: loads one artefact and drives carriers through it (also the smoke test `fss_sc_spi_memory_load`). A driver, **not** a model. |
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
