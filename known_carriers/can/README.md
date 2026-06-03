# can/ — classic CAN frame carrier shape

Classic CAN frames over FSS.  Carrier shape for the FMI Layered Standard
for Bus Communication (FMI-LS-BUS) `CanTransmit` operation (op 0x0010);
FSS packages the carrier without owning the protocol design.

## Canonical definition

The canonical carrier definition is [`frame.jsonnet`](frame.jsonnet) plus the
field table below.  There is no hand-written C accessor: in SystemC the
carrier id is recognised natively; other consumers resolve fields by qname
from the carrier meta at runtime.  `CMakeLists.txt` generates only the id +
CBOR meta (`fss/known_carriers/can_id.h`) from the composition.

## Atom composition

Faithful FMI-LS-BUS CanTransmit semantic fields (no FMI op-header):

| Offset | Size | Atom              |
|--------|------|-------------------|
| 0      | 4    | `can::Id`         |
| 4      | 1    | `can::Ide`        |
| 5      | 1    | `can::Rtr`        |
| 6      | 2    | `can::DataLength` |
| 8      | 8    | `can::Data` (inline; 8 bytes; `can::DataLength` bytes are valid) |
| —      | —    | `core::Extensions` (sub-meta; no data bytes) |

Total core data region: 16 bytes.

Per-field mutability, role, and phase are intrinsic to each atom; see
[`atoms/can/`](../../atoms/can/) for the atom catalogue.

`can::Data` is inline (not a local-ptr) because classic CAN payload is small
and fixed (≤8 bytes).

`core::Extensions` permits hops to wrap the carrier without changing the
carrier id; CAN-FD (`brs`/`esi`) and CAN-XL extensions ride as
`core::Extensions` (future).

The carrier id is the FNV-1a-64 of the canonical CBOR meta of this
composition, with the sub-meta exclusion rule applied
(see [docs/spec/01-carrier.md](../../docs/spec/01-carrier.md) §Identity).
