# FSS Specification — The Carrier Mechanism

Normative companion to `../cddl/fss-carrier.cddl`.  See
`../design/10-carrier-redesign.md` for the longer rationale and worked
examples.

## The carrier

The **carrier** is the only message shape FSS defines.  All FSS
interactions — bus transactions, configuration, lifecycle commands,
signalling, discovery, vendor extensions — are carriers exchanged over
a transport.

A carrier consists of three regions:

1. A 40-byte fixed **header** (5 × 64-bit words).
2. A **meta** region — a CBOR document conforming to the
   `fss-carrier.cddl` grammar.
3. A **data** region — raw bytes whose interpretation is defined
   entirely by the meta.

The byte layout is identical in-memory and on-wire; only the
interpretation of the two reference fields in the header shifts
(pointers in-memory; offsets on-wire).

## The header

Five 64-bit words, total 40 bytes.  All multi-byte values are
little-endian on the wire.

| Word | Byte off | Field         | In-memory                     | Wire                              |
|------|---------:|---------------|-------------------------------|-----------------------------------|
| 0    | 0        | `id`          | u64 (FNV-1a-64 of canonical CBOR meta) | u64 LE                  |
| 1    | 8        | `data_ptr`    | pointer to bytes              | u64 LE offset from carrier start  |
| 2    | 16       | `data_size`   | u64                           | u64 LE                            |
| 3    | 24       | `meta_ptr`    | pointer to bytes              | u64 LE offset from carrier start  |
| 4    | 32       | `meta_size`   | u64                           | u64 LE                            |

The `id` is REQUIRED at offset 0 of any in-memory or on-wire carrier
representation.  This guarantee enables a receiver to dispatch on `id`
with a single 8-byte load — no parsing of any other region required.

## The id

The `id` is the FNV-1a-64 hash of the canonical CBOR encoding of the
meta document:

```
id = FNV-1a-64(meta_bytes)
```

Where `meta_bytes` is the canonical CBOR encoding (RFC 8949 §4.2
deterministic encoding) of the meta document.  Two endpoints that
build the same logical layout produce the same `meta_bytes`, the same
`id`, and can therefore dispatch identically without out-of-band
coordination.

A receiver computing the `id` of an incoming meta SHOULD verify it
matches the carrier header's `id` field; mismatch indicates corruption
or non-canonical CBOR.

## The meta

A CBOR document conforming to `fss-carrier.cddl`:

```cddl
fss-meta = [* fss-meta-field]

fss-meta-field = {
    qname:        tstr,
    version:      tstr,
    encoding:     tstr,
    "byte-offset": uint .size 4,
    "byte-size":   uint .size 4,
    ? mutable:    bool,
    ? attrs:      {* tstr => any}
}
```

The meta MUST be encoded with deterministic CBOR encoding rules
(RFC 8949 §4.2): map keys sorted by canonical bytewise comparison,
smallest possible integer encoding, definite-length arrays and maps,
optional fields omitted when at their default value.

This canonicalisation is what makes the `id` content-addressable.

### Field semantics

- `qname` — globally unique descriptor identifier.  Reverse-DNS
  namespaced; example: `fss-community:tlm-fields/address`.
- `version` — semver-style (`MAJOR.MINOR.PATCH`).
- `encoding` — encoding tag (see §"Encodings" below).
- `byte-offset` — where this field's bytes start within the data region.
- `byte-size` — how many bytes the field occupies.  For variable-size
  fields (e.g. `fss:local-ptr`), this is the size of the *reference*
  (typically 8), not the pointed-to data.
- `mutable` — optional boolean (default `false`).  When `true`, the
  receiver MAY write to this field's bytes during handling.  Bridges
  preserve mutation visibility on round-trip.
- `attrs` — optional encoding-specific parameters.

### Field ordering

Field entries appear in the meta array in any order.  Bytes within the
data region are addressed by `byte-offset`; the array's order does not
imply byte order.

## The data

Raw bytes, length `data_size`.  Field offsets and sizes are described
entirely by the meta.  Multi-byte numeric encodings are little-endian.

Fields need not be contiguous; gaps are allowed and ignored.  Fields
MAY overlap, though this is unusual and discouraged.

## Encodings

The `encoding` tag identifies how to interpret a field's bytes.  The
standard's closed set v0.1:

| Tag                  | Bytes mean                                | Width      | Attrs       |
|----------------------|-------------------------------------------|------------|-------------|
| `u8` `u16` `u32` `u64` | unsigned int, little-endian             | 1 2 4 8    | —           |
| `i8` `i16` `i32` `i64` | signed int, two's complement, LE        | 1 2 4 8    | —           |
| `f32` `f64`          | IEEE 754 binary float, LE                 | 4 8        | —           |
| `bool`               | 0 = false, 1 = true                       | 1          | —           |
| `raw`                | uninterpreted bytes                       | from layout| —           |
| `utf8`               | UTF-8 text, no NUL                        | from layout| —           |
| `sub-carrier`        | a complete nested carrier                 | variable   | —           |
| `fss:local-ptr`      | 8 bytes interpreted as in-memory pointer  | 8          | `length_at` |
| `fss:local-ptr-nul`  | 8 bytes pointer to NUL-terminated UTF-8   | 8          | —           |

Total: ~16 standard tags.  Tag namespace conventions:

- `(no prefix)` — universal value types (`u32`, `raw`, etc.)
- `fss:local-*` — process-local; bridges MUST translate to portable
  form during cross-address-space serialisation.
- `tlm:*`, `axi:*`, `can:*` — community packages.
- `com.<vendor>:*` — vendor-defined.

Extensions: a receiver encountering an unknown encoding tag MAY:

- Forward the carrier verbatim (knows `byte_offset` and `byte_size`)
- Refuse to interpret the field
- Inspect the layout's `attrs` for hints

A receiver MUST NOT interpret unknown attrs.

### External-reference encodings

`fss:local-ptr` and `fss:local-ptr-nul` are **external-reference**
encodings: the field's bytes refer to data living elsewhere in
memory, not within the data region.

These encodings are meaningful only when sender and receiver share an
address space.  A bridge crossing an address-space boundary MUST
translate them — typically by following the pointer, copying the
pointed-to bytes inline into the wire form, and patching the
pointer slot with an offset.

`fss:local-ptr` requires the `length_at` attribute, naming the
`byte-offset` of a sibling field that holds the length of the
pointed-to data.

## Mutability

Carriers are mutable.  The receiver of a carrier MAY write into the
data region during handling.  Mutations are visible to the sender:

- **In-process**: receiver and sender share memory; writes are
  immediately visible after the receiver returns control.
- **Cross-address-space**: the bridge round-trips the carrier.
  Sends the carrier, blocks awaiting the receiver's reply (which
  carries the post-mutation state of the data region), applies that
  reply to the sender's original carrier, then unblocks the sender.

Bridges MUST preserve mutation visibility.  A v0.1 bridge MAY echo
the entire data region back; a future bridge MAY use the per-field
`mutable` annotation to send only mutable fields.  Either MUST
guarantee that any mutation a receiver makes is visible to the sender.

## Directionality

Connections between nodes are bidirectional.  Either side MAY initiate
carriers on the connection at any time.  The "initiator" / "target"
labels are *per-call*, not per-connection.

This supports without any extra mechanism:

- **Synchronous request-response** (TLM `b_transport`): the receiver
  mutates the carrier; the sender sees the mutations on return.
- **Callbacks**: a target, mid-handling, builds a carrier and sends
  it back along the connection.
- **Wake-ups / interrupts**: a target proactively sends a carrier to
  the initiator at any time.
- **Phased protocols**: each phase mutates a status field in the
  carrier; the layout `id` stays the same.

## Universality

The carrier mechanism is the unit of communication for **all** FSS
interactions: transactions, configuration, lifecycle, signalling,
discovery, vendor extensions.  Standards and community packages built
on FSS define layouts (and their canonical ids) for the patterns they
need.  This standard does not enumerate communication patterns —
they emerge from the layouts community packages publish.

## Hierarchy

Carriers nest via the `sub-carrier` encoding.  A field with this
encoding contains a complete carrier (40-byte header + meta + data).
The nested carrier brings its own `id` and meta; receivers can
dispatch recursively or treat it as opaque.

A nested carrier's size is variable.  Therefore fields appearing in
the parent's layout *after* a `sub-carrier` field cannot have
compile-time-constant offsets — receivers must compute them at
runtime.  Layouts intended for high-throughput dispatch SHOULD place
`sub-carrier` fields last or avoid them entirely.

## What FSS carriers do not express

These limitations are deliberate.  FSS carriers express **transactional
messaging with predictable wire shapes** — like the traffic on a
hardware bus.  Use other formats (CBOR, Avro, Arrow, gRPC) for general
data interchange.

- **No arbitrary-precision numbers.**  No BigInt, decimals, big floats.
  Encode as `raw` and document outside FSS.
- **No variable-length scalars.**  No varints; each scalar has fixed width.
- **No native arrays of non-byte types.**  Use `raw` or `sub-carrier`.
- **No timestamps as first-class types.**  Use `u64` of nanoseconds
  (or any agreed unit), document the convention.
- **No optional fields in a layout.**  A field is either in the layout
  or it isn't.  Two senders with optional shapes use different layouts
  (different ids).
- **No tagged unions / variants.**  Use a discriminator field plus a
  `sub-carrier` whose `id` is the variant tag.
- **No cyclic references.**  Sub-carriers are trees, not graphs.
- **No portable pointers.**  `fss:local-ptr` is process-local;
  bridges translate to portable form during serialisation.
- **No native typed collections** (lists, sets, maps).  Use sub-carriers.

## Relationship to similar formats

The carrier wire form takes inspiration from FlatBuffers (offset-
addressed field access, separation of fixed-layout from evolvable
structures) and from SBE (the templateId/dispatch model), but is
intentionally smaller in scope and not interoperable with either at
the byte level.

CBOR is used in exactly one place — encoding the meta — because the
meta is irregular metadata where self-description is genuinely useful.
The data region is raw bytes, interpreted by the meta; per-field CBOR
tags would be wasteful.

## Wire-efficiency

The meta is parsed once per layout (typically at start-of-day) and
cached by `id`.  Subsequent carriers with the same `id` skip meta
parsing entirely — dispatch is one 8-byte load.

For very high-frequency cross-process transports, a sender MAY cache
"I have sent this layout to this peer recently" and elide the meta
on subsequent messages, with the receiver requesting it back if
missing.  This is a transport-level optimisation; the standard's
canonical wire form always includes the meta.

## Forwarding semantics (the key extensibility property)

A node that does not recognise a carrier's `id` MUST be able to
forward the carrier unchanged.  Knowing `data_size` and `meta_size`
from the header is enough; no interpretation is needed.

This guarantees that adding new descriptor packages and layouts
anywhere in the federation never breaks intermediate nodes.

This is the central reason the carrier mechanism exists: any node,
any vendor, any time can add new layouts, and the rest of the
federation continues to function.
