// CAN carrier shape — classic CAN frame (in-process form).
//
// Spec:           FMI Layered Standard for Bus Communication (FMI-LS-BUS)
// Atom registry:  atoms/can/
//
// A faithful in-process representation of the FMI-LS-BUS CanTransmit
// operation (op 0x0010, fmi3LsBusCanOperationCanTransmit): five semantic
// fields mapped to fixed byte offsets.
//
// Semantic fields only — the FMI-LS-BUS operation header (opCode/length)
// is NOT carried; the FSS carrier id + meta play that role, per the same
// principle as the TLM GP carrier.
//
// Classic CAN payload is small and fixed (≤8 bytes), so can::Data is
// INLINE (byte_size: 8) — no fss:local-ptr needed.
//
// Field map (byte_offset : atom : size):
//   0   can::Id           4   uint32 — CAN message identifier
//   4   can::Ide          1   uint8  — 0=Standard (11-bit), 1=Extended (29-bit)
//   5   can::Rtr          1   uint8  — 0=Data frame, 1=Remote frame
//   6   can::DataLength   2   uint16 — valid byte count in can::Data (0..8)
//   8   can::Data         8   bstr   — inline payload (classic CAN ≤8 bytes)
//       core::Extensions       sub-meta (no data-region bytes)
//
// Total core data region: 16 bytes.
//
// CAN-FD (brs/esi) and CAN-XL extensions ride as core::Extensions (future).

local can  = import '../../atoms/can.libsonnet';
local core = import '../../atoms/core.libsonnet';

{
  name: 'can::frame',
  atoms: [
    // CAN message identifier (11-bit standard or 29-bit extended, per can::Ide).
    { atom: can.Id,         byte_offset: 0 },

    // Identifier extension flag (Standard=0, Extended=1).
    { atom: can.Ide,        byte_offset: 4 },

    // Remote transmission request (Data=0, Remote=1).
    { atom: can.Rtr,        byte_offset: 5 },

    // Number of valid payload bytes in can::Data (0..8 for classic CAN).
    { atom: can.DataLength, byte_offset: 6 },

    // Inline payload; classic CAN ≤8 bytes, of which DataLength are valid.
    { atom: can.Data,       byte_offset: 8, byte_size: 8 },

    // Extension hook (sub-meta): no data-region bytes; excluded from the
    // id hash per docs/spec/01-carrier.md §Identity.
    { atom: core.Extensions },
  ],
}
