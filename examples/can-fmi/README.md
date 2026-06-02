# can-fmi — clean FMI 3.0 / LS-BUS CAN models

Two FMI 3.0 Network FMUs and a co-simulation harness that wires them
together as a trivial CAN bus. **Nothing here references FSS.** These are
ordinary FMI models implementing the [FMI-LS-BUS](https://github.com/modelica/fmi-ls-bus)
layered standard — the kind of existing model an FSS adapter would later
wrap. They build and run standalone; the FSS adapter is a separate concern.

## What they implement

The FMI-LS-BUS **low-cut** CAN convention:

- Bus Operations (here, `CanTransmit` frames) are serialised into a byte
  buffer and carried over FMI 3.0 **binary variables** (`Tx_Data` / `Rx_Data`).
- **Clocks** signal when a frame is sent/received (`Tx_Clock` / `Rx_Clock`);
  the FMUs set `hasEventMode="true"` and do the work in Event Mode.
- Operations are packed/iterated with the LS-BUS utility macros
  (`FMI3_LS_BUS_CAN_CREATE_OP_CAN_TRANSMIT`, `FMI3_LS_BUS_READ_NEXT_OPERATION`)
  from `fmi3LsBusUtilCan.h` — the models do not hand-roll the wire format.

| FMU | Role | Variables |
|---|---|---|
| `can_initiator` | sender | `Tx_Clock` (output, periodic), `Tx_Data` (binary output), `TxCount` (uint64) |
| `can_target` | receiver | `Rx_Clock` (input, triggered), `Rx_Data` (binary input), `LastId` / `RxCount` / `LastByte0` / `LastDlc` (outputs) |

`can_initiator` emits one CAN frame (id `0x100`, 8-byte payload whose first
byte is an incrementing counter) per `Tx_Clock` tick. `can_target` decodes
each frame and exposes the last one plus a running count, so the harness can
assert exactly what arrived.

Each FMU ships a schema-valid `modelDescription.xml` (validated against the
FMI 3.0 XSD) declaring these variables. (`.fmu` zip packaging for external
tools is a later step; the in-repo harness loads the built shared modules
directly.)

## The harness as a bus

`harness_fmi_can` loads both FMUs (`dlopen`, `RTLD_LOCAL` so the two
identically-named `fmi3*` symbol sets stay private), instantiates them as
Co-Simulation with Event Mode, and steps them. It plays the **bus
simulation**: when the initiator's `Tx_Clock` ticks it harvests the
serialised operation from `Tx_Data` and delivers it to the target's
`Rx_Data`, activating `Rx_Clock`. It exits 0 iff the target received exactly
the frames the initiator sent.

## Run

```sh
cmake -B build -DFSS_FETCH_FMI=ON      # fetches FMI 3.0 + LS-BUS headers
cmake --build build --target harness_fmi_can
ctest --test-dir build -R can_fmi_roundtrip --output-on-failure
```

Expected: `[OK] can-fmi round-trip: 16 CAN frames delivered`.
