# Examples

Two kinds of thing live here, and the distinction matters:

1. **Clean models** — initiators, targets, and harnesses that are **wholly
   FSS-independent**. Ordinary SystemC / FMI / Python / Rust models that build
   and run on their own. These are the corpus an FSS adapter would later wrap;
   they must work *without* FSS first.
2. **FSS drivers** — programs whose job *is* to exercise FSS (load an
   artefact, drive a carrier). These depend on FSS by definition.

## The CAN-target corpus — one shape, four languages

The same **CAN target** appears in four languages, each in its own idiom,
**none aware of the others** (no shared code). That is the point: it lets us
build different *federations* later by writing FSS adapters that map each to
a common carrier — and it stress-tests whether the atom/protocol model
generalises across genuinely independent implementations.

Common CAN frame shape (each language re-declares it):

| field | meaning |
|---|---|
| `id`   | 11-bit / 29-bit CAN identifier (stored as 32-bit) |
| `dlc`  | data length, 0..8 |
| `data` | up to 8 payload bytes |

Every target presents the same observable behaviour: receive frames, expose
`last_id` / `last_byte0` / `rx_count`. Each self-test sends 16 frames
(id `0x100`, first payload byte = an incrementing counter) and checks
`received=16, last_id=0x100, last_byte0=15`.

| Directory | Language | How "CAN" | Runs standalone via |
|---|---|---|---|
| `can-fmi/` | FMI 3.0 | **real FMI-LS-BUS** CanTransmit ops over binary vars + Tx/Rx clocks | `harness_fmi_can` (FMU importer) — ctest `can_fmi_roundtrip` |
| `can-systemc/` | SystemC | standard TLM-2.0 `b_transport`; CAN on a generic payload (address=id, data=payload, length=dlc) | `sc_can_demo` (`sc_main`) — ctest `can_systemc_roundtrip` |
| `can-python/` | Python | `CanFrame` / `CanTarget` dataclasses | `can_target.py --selftest` — ctest `can_python` |
| `can-rust/` | Rust | `CanFrame` / `CanTarget` structs | `can_target_selftest` bin — ctest `can_rust` |

The FMI one is the most faithful (it implements the actual LS-BUS wire
convention); the other three invent a deliberately CAN-like structure, which
is enough to federate against. See each directory's README / source header.

## Other SystemC building blocks (TLM-2.0)

Pre-CAN building blocks, still used by the FSS round-trip demo below:

| Directory | Role | What |
|---|---|---|
| `sc_initiator/` | initiator | TLM-2.0 initiator: `b_transport` + DMI |
| `sc_spi_controller/` | target+initiator | Pass-through SPI bridge |
| `sc_spi_memory/` | target | 4 KiB SystemC TLM memory with DMI |
| `harness_sc_only/` | harness | `sc_initiator` → `sc_spi_controller` → `sc_spi_memory`; pure SystemC |

## FSS drivers (depend on FSS)

| Directory | What |
|---|---|
| `fss_sc_spi_memory/` | FSS-wrapped SystemC artefact (`sc_spi_memory` exported as an FSS `.dylib`) |
| `fss_load_probe/` | FSS host driver: loads `fss_sc_spi_memory` and drives carriers through it. A test driver, **not** a model. |

## Build

```sh
cmake -B build -DFSS_BUILD_EXAMPLES=ON   # fetches SystemC, CCI, FMI + LS-BUS
cmake --build build
ctest --test-dir build --output-on-failure
```

`-DFSS_BUILD_EXAMPLES=ON` auto-enables the SystemC and FMI fetches. Each
example skips cleanly if its toolchain is absent (SystemC / FMI headers /
`python3` / `cargo`).
