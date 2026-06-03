// CAN carrier shape — classic CAN frame (in-process form).
//
// Spec:           FMI Layered Standard for Bus Communication (FMI-LS-BUS)
// Atom registry:  atoms/txn/ (shared roles) — plus one inline CAN-specific field
//
// A faithful in-process representation of the FMI-LS-BUS CanTransmit
// operation (op 0x0010, fmi3LsBusCanOperationCanTransmit): five semantic
// fields mapped to fixed byte offsets.
//
// Semantic fields only — the FMI-LS-BUS operation header (opCode/length)
// is NOT carried; the FSS carrier id + meta play that role, per the same
// principle as the TLM GP carrier.
//
// The id, operation, length, and data fields are shared txn:: roles:
//   txn::Locator   — the CAN message identifier (bus address)
//   txn::Operation — maps rtr: data=Write (0), remote=Read (1); encoding
//                    overrides the default (Write=0/Read=1) to match the
//                    FMI-LS-BUS byte value (data=0/remote=1)
//   txn::Length    — the DLC / data byte count
//   txn::Data      — inline 8 bytes (classic CAN); no layout/length_at
// Only the identifier-extension flag is CAN-specific; it is NOT reusable
// vocabulary, so — like tlm::GpOption — it is defined INLINE here (qname
// can::Ide) rather than as a registry atom.  CAN therefore adds no shared
// vocabulary at all.  CAN-FD and CAN-XL extensions ride core::Extensions
// (future).
//
// Classic CAN payload is small and fixed (≤8 bytes), so txn::Data is
// INLINE (byte_size: 8) — no fss:local-ptr needed.
//
// Field map (byte_offset : atom : size):
//   0   txn::Locator    4   uint32 — CAN message identifier
//   4   can::Ide        1   uint8  — inline; Standard=0 (11-bit), Extended=1 (29-bit)
//   5   txn::Operation  1   uint8  — enc:{Write=0, Read=1} (rtr: data=0, remote=1)
//   6   txn::Length     2   uint16 — valid byte count in txn::Data (0..8)
//   8   txn::Data       8   bstr   — inline payload (classic CAN ≤8 bytes)
//       core::Extensions     sub-meta (no data-region bytes)
//
// Total core data region: 16 bytes.

local txn  = import '../../atoms/txn.libsonnet';
local core = import '../../atoms/core.libsonnet';

{
  name: 'can::frame',
  atoms: [
    // CAN message identifier (11-bit standard or 29-bit extended, per can::Ide).
    { atom: txn.Locator,   byte_offset: 0, byte_size: 4 },

    // Identifier extension flag — CAN-specific, defined inline (not reusable
    // vocabulary, so not a registry atom; cf. tlm::GpOption).
    { atom: {
        qname:            'can::Ide',
        version:          1,
        wire:             'uint',
        default_encoding: { Standard: 0, Extended: 1 },
        mutable_by:       'initiator',
        read_by:          'target',
        phase:            'request',
        description:      'Identifier extension: Standard (11-bit) / Extended (29-bit).',
      },
      byte_offset: 4, byte_size: 1 },

    // Remote transmission request: data=Write (0), remote=Read (1).
    // Encoding overrides txn::Operation default to match FMI-LS-BUS rtr byte value.
    { atom: txn.Operation, byte_offset: 5, byte_size: 1, encoding: { Write: 0, Read: 1 } },

    // Number of valid payload bytes in txn::Data (0..8 for classic CAN).
    { atom: txn.Length,    byte_offset: 6, byte_size: 2 },

    // Inline payload; classic CAN ≤8 bytes, of which txn::Length are valid.
    { atom: txn.Data,      byte_offset: 8, byte_size: 8 },

    // Extension hook (sub-meta): no data-region bytes; excluded from the
    // id hash per docs/spec/01-carrier.md §Identity.
    { atom: core.Extensions },
  ],
}
