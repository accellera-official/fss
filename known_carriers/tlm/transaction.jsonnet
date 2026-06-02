// TLM carrier shape — read/write memory-mapped transactions (in-process form).
//
// Spec:           docs/spec/04-protocols.md
// Atom registry:  atoms/{txn,fss}/
//
// A faithful in-process representation of the TLM-2.0 tlm_generic_payload
// (IEEE 1666.1 §6): 10 attributes mapped to fixed byte offsets.
//
// This composition is the IN-PROCESS form: txn::Data and txn::ByteEnable use
// layout fss:local-ptr.  Wire transports MUST inline the pointed-to bytes and
// drop the layout per docs/spec/02-encodings.md §FSS layout constructs —
// the wire form is the atom's plain CDDL bstr.  That produces a carrier
// with a different id from the in-process form.
//
// Field map (byte_offset : atom : size):
//   0   txn::Address64        8   uint64 — target physical address
//   8   txn::Command          4   uint32 enum (Read=0, Write=1, Ignore=2)
//  12   txn::Length32         4   uint32 — data byte count
//  16   txn::Data             8   fss:local-ptr (points to Length32 bytes)
//  24   txn::Status           4   int32 tlm_response_status (Ok=1)
//  28   txn::StreamingWidth   4   uint32 — wrap stride
//  32   txn::ByteEnable       8   fss:local-ptr (points to ByteEnableLength bytes)
//  40   txn::ByteEnableLength 4   uint32 — byte-enable count (0 = disabled)
//  44   txn::DmiAllowed       1   bool — target DMI hint
//  48   tlm::GpOption         4   uint32 enum (inline; MinPayload=0, FullPayload=1/2)
//       core::Extensions          sub-meta (no data-region bytes)
//
// mutable_by / read_by / phase are intrinsic to each atom (see the
// imported atom records).  This composition only specifies layout
// (qname/version/byte_offset, plus byte_size/layout/attrs where the
// atom is variable-width or the protocol overrides).

local txn = import '../../atoms/txn.libsonnet';
local core = import '../../atoms/core.libsonnet';

{
  name: 'tlm::transaction',
  atoms: [
    // Target physical address.
    { atom: txn.Address64,        byte_offset:  0 },

    // Operation code (Read=0, Write=1, Ignore=2).
    { atom: txn.Command,          byte_offset:  8 },

    // Number of bytes in txn::Data.
    { atom: txn.Length32,         byte_offset: 12 },

    // Payload bytes.  In-process: pointer outside the carrier's data region.
    { atom: txn.Data,             byte_offset: 16,
      layout: 'fss:local-ptr',
      attrs:  { length_at: 'txn::Length32' } },

    // Response code (TLM tlm_response_status; Ok=1, Incomplete=0 initial).
    { atom: txn.Status,           byte_offset: 24 },

    // TLM-2.0 streaming width; equals Length32 for linear transfers.
    { atom: txn.StreamingWidth,   byte_offset: 28 },

    // Byte-enable mask pointer (fss:local-ptr; ByteEnableLength bytes).
    { atom: txn.ByteEnable,       byte_offset: 32,
      layout: 'fss:local-ptr',
      attrs:  { length_at: 'txn::ByteEnableLength' } },

    // Byte-enable mask length (0 = no mask).
    { atom: txn.ByteEnableLength, byte_offset: 40 },

    // Target DMI hint (bool; 1 byte at offset 44; 3-byte pad to 48).
    { atom: txn.DmiAllowed,       byte_offset: 44 },

    // TLM generic-payload `option` — a TLM memory-management artifact, NOT a
    // generic transactional field, so it is defined inline here (not a reusable
    // txn:: atom).  No meaning on b_transport; carried only so the flat/foreign
    // form is a faithful generic-payload image.
    { atom: {
        qname:          'tlm::GpOption',
        version:        1,
        wire:           'uint .size 4',
        allowed_values: { MinPayload: 0, FullPayload: 1, FullPayloadAccepted: 2 },
        mutable_by:     'initiator',
        read_by:        'target',
        phase:          'request',
        description:    'TLM-2.0 generic-payload option attribute; selects minimal vs full attribute set on the DMI / debug-transport interfaces only; no meaning for a b_transport transaction.  Carried for faithful generic-payload reconstruction.',
      },
      byte_offset: 48 },

    // Extension hook (sub-meta): no data-region bytes; excluded from the
    // id hash per docs/spec/01-carrier.md §Identity.
    { atom: core.Extensions },
  ],
}
