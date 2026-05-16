# FSS carrier-mechanism redesign — design notes

**Status: draft, agreed but not implemented.**  These notes capture the
result of a multi-session design conversation that supersedes the bag
mechanism (cddl/fss-bag.cddl, spec/02-bag-mechanism.md) and the
fast-path-delegate optimisation (fss-runtime-c/include/fss/fast-path-tlm.h).
The migration plan is at the end of this file.

This file is intended to be self-contained.  Anyone — a new
contributor, a future Claude session, or a code-review tool — should
be able to read this single file and have enough context to perform
the implementation work.

---

## 1. Why we are replacing the bag mechanism

The original FSS bag mechanism (see `spec/02-bag-mechanism.md` and
`fss-runtime-c/include/fss/bag.h`) treats every message as a list of
self-describing fields, each tagged with a `(qname, version, encoding,
bytes)` tuple.  Field lookup at the receiver is a linear scan with
strcmp on qnames.

Measurements (`benchmarks/RESULTS.md`) showed that on the hot path
(TLM-rate transactions) the strcmp scan dominates:

| Variant                           | ns/call |
|-----------------------------------|--------:|
| In-proc, fresh bag per call       |   154   |
| In-proc, pre-filled bag           |    89   |
| In-proc, native fnptr (baseline)  |     0.3 |

Roughly 90 ns of overhead per call comes from bag mechanics, primarily
the strcmp-by-qname lookups in the receiver.  We tried to escape this
with a "fast-path delegate" capability — a probe at connect time that
returned a function pointer and let the wrapper bypass the bag entirely.
That worked (~2 ns/call) but only as a special case; it was a hack
papering over a flaw in the bag model rather than fixing it.

**The carrier mechanism is the real fix.**  It eliminates per-call
qname lookup in the hot path while remaining fully dynamic and
schema-evolving.  It collapses these previously-distinct concepts into
one model:

- "bag" (the schema-evolving form)
- "pre-filled bag" (the optimised hot path)
- "fast-path delegate" (the bypass-the-bag escape hatch)
- "TLM socket pass-through" (the SystemC-specific zero-overhead case)

All four become specific configurations of the carrier.

A working in-proc prototype (`fss-runtime-c/include/fss/carrier.h`,
`benchmarks/bench_inproc.c` Variant D) has demonstrated 5.6 ns/call —
within 2.5× of the hand-coded fast-path delegate, and 16× faster than
the pre-filled bag — using a fully general layout-described mechanism.
This document specifies the production form of that mechanism.

---

## 2. The model in one paragraph

A **carrier** is a 5-word in-memory or on-wire header pointing at two
byte regions: the **data** (the transmitted content) and the **meta**
(a CBOR-encoded description of the content's byte layout).  The
header's first word is a content-addressable **id** computed by hashing
the canonical CBOR meta — two endpoints that agree on the layout
produce the same id without coordination.  Receivers may dispatch on
id alone (no parsing needed, layout known a priori) or, on first sight
of an unfamiliar id, parse the meta once and cache the result.  The
data region is raw bytes; the meta tells anyone who needs to know
which fields live at which offsets, what encoding they use, and how
to interpret them.  **Carriers are mutable**: a receiver MAY write
into the data region, and those mutations are visible to the sender
(directly in-process, via bridge round-trip across address-space
boundaries).  This is the universal substrate FSS uses for *all*
interactions — bus traffic, configuration, lifecycle, signalling,
discovery — not just transactional bus traffic.

---

## 3. Decisions locked in

| Concern | Choice | Why |
|---------|--------|-----|
| In-memory header shape | 5 words: `id`, `data_ptr`, `data_size`, `meta_ptr`, `meta_size` | Fixed offsets enable single-load id dispatch; explicit sizes enable blind-copy by forwarders |
| Wire header shape | Same 5 words; pointer fields are u64 little-endian offsets from carrier start | Same byte layout, only interpretation of the two reference fields shifts |
| `id` location | First 8 bytes (offset 0), little-endian | One load instruction extracts the dispatch key — no parsing required |
| `id` value | FNV-1a-64 of the canonical CBOR encoding of the meta | Content-addressable; two senders agree without coordination |
| Meta encoding | CBOR (deterministic per RFC 8949 §4.2) | Self-describing, standard tooling, parsed once and cached |
| Meta grammar | CDDL — array of `{qname, version, encoding, byte_offset, byte_size, ?attrs}` | Concise spec, ~12 lines normative |
| Data encoding | Raw bytes, interpreted per meta | Hot path, no per-field encoding overhead |
| Encoding tag system | Strings with namespaced prefixes (`fss:*`, `tlm:*`, `com.acme:*`) | Open-ended; standard manages canonical set |
| Field relationships | Encoded in `attrs` on the dependent field (option (b) from the design discussion) | Mechanically machine-readable; survives qname renames; supports multiple pairs per layout |
| Hierarchy | `sub-carrier` encoding; sub-carrier brings its own header | Recursive when needed; flat when not |
| Mutability | Receivers MAY write into the data region; bridges preserve mutation visibility | Supports TLM b_transport-style synchronous mutation; foundational for ISS-style use cases |
| Connection directionality | Bidirectional; either side may initiate carriers | Supports callbacks, async signals, full-duplex protocols without extra mechanism |
| Per-field mutability annotation | Optional `mutable: bool` flag in the meta-field (default false) | Documents intent for tools; bridges may use it for wire-efficiency, but are not required to |

---

## 4. The carrier wire form (and in-memory form)

### 4.1 The 5-word header

```
Word  Byte off  Field        In-memory                Wire
----  --------  -----        ---------                ----
  0          0  id           u64 (FNV-1a hash)        u64 LE
  1          8  data_ptr     pointer to bytes         u64 LE offset from carrier start
  2         16  data_size    u64                      u64 LE
  3         24  meta_ptr     pointer to bytes         u64 LE offset from carrier start
  4         32  meta_size    u64                      u64 LE
  -         40  -            -                        first byte of meta or data region
```

**40 bytes, naturally aligned.**  The byte layout is identical
in-memory and on-wire; only the interpretation of words 1 and 3 shifts
by context.  All multi-byte values are little-endian on wire.

In C:

```c
typedef struct fss_carrier {
    uint64_t  id;
    void     *data_ptr;
    uint64_t  data_size;
    void     *meta_ptr;
    uint64_t  meta_size;
} fss_carrier_t;
```

### 4.2 Allocation patterns

Three patterns are explicitly supported and should be documented:

**(i) Header + heap pointers (most flexible).**  Each of `data` and
`meta` is a separately heap-allocated buffer.  The header refers to
them.  Used when carriers are short-lived and content varies per call.

**(ii) Derived structure (zero-allocation hot loops).**  The user
defines a wrapper struct that contains the carrier header followed by
fixed-size storage for the data and meta.  Pointers in the header
refer to the storage within the same struct.

```c
struct my_tlm_carrier {
    fss_carrier_t       header;            /* 40 bytes */
    bench_tlm_payload_t data_storage;      /* 28 bytes */
    uint8_t             meta_storage[256]; /* CBOR-encoded layout */
};

struct my_tlm_carrier c;
c.header.id        = canonical_layout_id;
c.header.data_ptr  = &c.data_storage;
c.header.data_size = sizeof c.data_storage;
c.header.meta_ptr  = c.meta_storage;
c.header.meta_size = canonical_meta_size;
```

The whole thing is one stack/static allocation.  A single
`memcpy(dst, &c, total_size)` produces a self-contained transmissible
blob — but to do this safely, the carrier needs **wire-form
construction** (replace pointers with offsets); see §4.4.

**(iii) Wire view (zero-copy receive).**  The receiver gets a flat
buffer from the transport.  It interprets the first 40 bytes as the
header, with the pointer fields treated as offsets-from-start (then
optionally fixed up to absolute pointers if the buffer's lifetime
permits).  No allocation needed for receive.

The standard MUST permit all three patterns.  The header shape doesn't
distinguish between them.

### 4.3 The `data` region

Raw bytes.  Length is `data_size`.  Field offsets and sizes within
this region are described entirely by the meta.  Fields need not be
contiguous; gaps are allowed and ignored.  Fields MAY overlap, though
this is unusual and discouraged.

The data region's byte order is little-endian for multi-byte standard
encodings (see §6.1).  Native-cast access in-memory works only when
the receiver's ABI matches the layout.  Cross-ABI receivers MUST use
the meta to access fields by offset.

### 4.4 The `meta` region

CBOR document conforming to the `fss-meta` grammar (§5).  Encoded with
RFC 8949 §4.2 deterministic encoding rules:

- Map keys sorted by canonical bytewise comparison
- Smallest possible integer encoding
- Definite-length encoding for arrays and maps
- No tags except where mandated

This canonicalisation is what makes the `id` content-addressable.

### 4.5 Computing the `id`

```
id = FNV-1a-64(meta_bytes)
```

where `meta_bytes` is the canonical-CBOR encoding of the meta document.
Two senders that build the same logical layout produce the same
`meta_bytes` and therefore the same `id`.

FNV-1a-64 is chosen for:
- One-pass streamable computation
- No allocations
- ~10 lines of C
- Negligible collision probability for any practical number of layouts

```c
static uint64_t fnv1a_64(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint64_t       h = 0xcbf29ce484222325ULL;
    while (len--) {
        h ^= *p++;
        h *= 0x100000001b3ULL;
    }
    return h;
}
```

A receiver computing `id` of an incoming meta SHOULD verify it matches
the carrier header's `id` field; mismatch indicates corruption or
non-canonical CBOR.

---

## 5. Meta grammar (CDDL)

```cddl
fss-meta = [* fss-meta-field]

fss-meta-field = {
    qname:       tstr,
    version:     tstr,
    encoding:    tstr,
    byte-offset: uint .size 4,
    byte-size:   uint .size 4,
    ? mutable:   bool,                ; default false; receiver may write
    ? attrs:     {* tstr => bstr}
}
```

That is the complete normative grammar.  Thirteen lines.

**Field semantics:**

- `qname`: the field's identity.  Reverse-DNS namespaced.  Examples:
  `fss-community:tlm-fields/address`, `com.acme:smmu-extra/stream-id`.
- `version`: the descriptor version using semver semantics (`MAJOR.MINOR.PATCH`).
- `encoding`: the encoding tag — see §6.
- `byte-offset`: where in the data region the field's bytes start.
- `byte-size`: how many bytes the field occupies.  For variable-size
  fields (e.g. `fss:local-ptr` referring to N bytes elsewhere), this
  is the size of the *reference* (e.g. 8 for a pointer), not the
  pointed-to data.
- `mutable`: optional boolean (default `false`).  When `true`, the
  receiver of a carrier MAY write into this field's bytes during
  handling.  Bridges preserve mutation visibility on round-trip
  (see §8).  v0.1 implementations MAY ignore this annotation and
  echo the entire data region; future versions MAY use it to send
  only mutable fields back, reducing wire bandwidth.
- `attrs`: optional encoding-specific parameters (§6.3).  Most fields
  have no attrs.

Field order in the array is significant: it is the order the fields
appear at increasing `byte-offset` (though the standard does not
require offsets to be monotonic — a producer MAY omit padding by
placing fields out-of-order, though monotonic is recommended for
human inspection).

---

## 6. Encoding tags

The `encoding` field is a string identifying how to interpret the
field's bytes.  Encoding tags are namespaced.

### 6.1 Standard encodings (`fss:*` namespace, no prefix needed)

These are the canonical encodings every conformant FSS implementation
MUST recognise.  All multi-byte numeric encodings are little-endian.

| Tag | Bytes mean | Width | Attrs |
|-----|-----------|-------|-------|
| `u8`, `u16`, `u32`, `u64` | unsigned int, LE | 1, 2, 4, 8 | — |
| `i8`, `i16`, `i32`, `i64` | signed int (two's complement, LE) | 1, 2, 4, 8 | — |
| `f32`, `f64` | IEEE 754 binary float, LE | 4, 8 | — |
| `bool` | 0 = false, 1 = true | 1 | — |
| `raw` | uninterpreted bytes | from `byte-size` | — |
| `utf8` | UTF-8 text, no NUL | from `byte-size` | — |
| `sub-carrier` | a complete nested carrier (40-byte header + meta + data) | variable | — |
| `fss:local-ptr` | 8 bytes interpreted as an in-memory pointer | 8 | `length_at` (required) — see §6.2 |
| `fss:local-ptr-nul` | 8 bytes pointer to a NUL-terminated UTF-8 string | 8 | — |

Total: 16 standard tags.  The grammar permits more; future versions
of the standard may add to this set.

### 6.2 External-reference encodings

`fss:local-ptr` and `fss:local-ptr-nul` are *external-reference*
encodings — the field's bytes refer to data living elsewhere in
memory (specifically, outside the data region).  These encodings are
only meaningful when sender and receiver share an address space.

A bridge crossing an address-space boundary (a Zenoh peer, a TCP
serialiser, an FMI shell sending across processes) MUST translate
these encodings to a portable form during serialisation.  See §6.4.

**`fss:local-ptr` requires the `length_at` attribute:**

```
attrs: {
    "length_at": <byte_offset of the field giving the pointed-to length>
}
```

The `length_at` value is encoded as a CBOR unsigned integer (the
attrs map's value is bytes, so this is the CBOR encoding of an
unsigned integer in those bytes; a parser interprets per the rules
of the encoding).

Example: a TLM data pointer:

```
field 2: { qname: "tlm/data_length", encoding: "u32",
           byte_offset: 12, byte_size: 4 }
field 3: { qname: "tlm/data_ptr",    encoding: "fss:local-ptr",
           byte_offset: 16, byte_size: 8,
           attrs: { "length_at": <bytes encoding u32 12> } }
```

A bridge serialising this carrier:
1. Reads field 2 (length) — say it's 64.
2. Reads field 3 (pointer) — 8 bytes, dereferences as a pointer.
3. Reads 64 bytes from that pointer.
4. Constructs a wire form where those 64 bytes are inlined.

A bridge deserialising a wire form produced this way:
1. Reads the inlined bytes (64 of them).
2. Allocates a buffer for them.
3. Sets the corresponding pointer field in the in-memory data region.

The bridge is generic — it does this for any layout containing
`fss:local-ptr` fields.  Domain code (TLM wrapper, etc.) does not
need to know about the bridge logic.

### 6.3 The attrs mechanism

Some encodings need parameters.  These go in the optional `attrs`
field of the meta-field:

```cddl
attrs: {* tstr => bstr}
```

A map from string keys to byte values.  The interpretation of each
attr is determined by the encoding tag.  Standard encodings document
their attrs in §6.1; vendor or community encodings document their own.

For a bridge encountering an unknown encoding tag:
- It SHOULD copy bytes verbatim using `byte-size` and offset (forwarding works)
- It MUST NOT interpret unknown attrs

Example attr definitions (illustrative; not all in the standard yet):

| Encoding | Attrs |
|----------|-------|
| `fss:local-ptr` | `length_at: u32` |
| `fss:local-ptr-nul` | none |
| `array` (hypothetical future) | `element_size: u32`, `count_at: u32` |
| `bitfield` (hypothetical future) | `bit_offset: u8`, `bit_width: u8` |
| `com.acme:fp16-vec` | `element_count: u32` |

### 6.4 Tag namespace conventions

| Prefix | Owner | Bridge handling |
|--------|-------|-----------------|
| (no prefix, `u32`, `raw`, etc.) | Standard core types | Always portable; bridge passes bytes |
| `fss:local-*` | Standard, in-process only | Bridge MUST translate during cross-address-space serialisation |
| `fss:wire-*` | Standard, portable types | Bridge passes bytes |
| `tlm:*`, `axi:*`, `can:*` | Community packages | Bridge passes bytes; domain receivers interpret |
| `com.<vendor>:*` | Vendor | Bridge passes bytes; vendor-aware receivers interpret |
| `org.<org>:*` | Organisation | Bridge passes bytes; org-aware receivers interpret |

A bridge that recognises a tag's prefix can decide handling without
knowing the tag itself:
- `fss:local-*` → translate
- everything else → pass bytes through

---

## 7. Sub-carriers

The `sub-carrier` encoding indicates the field's bytes are themselves
a complete carrier (40-byte header + meta + data).  Used for
hierarchy (e.g. an AXI burst with multiple beats, an interrupt
aggregator with per-source descriptors).

The sub-carrier brings its own `id` and meta.  Receivers can dispatch
recursively or treat it as opaque.

**Performance note:** a sub-carrier's total size is variable (read its
header to find out).  Therefore fields appearing in the parent's
layout *after* a sub-carrier field cannot have compile-time-constant
offsets — the receiver must compute them at runtime by reading the
sub-carrier's size from its own header.

**Spec guidance:**

> Layouts intended for high-throughput dispatch SHOULD place
> `sub-carrier` fields last (so all preceding fields have constant
> offsets) or avoid them entirely (use multiple sibling layouts
> instead of one nested one).

---

## 8. Mutation, directionality, and signalling

### 8.1 Carriers are mutable

The receiver of a carrier MAY write into the data region during
handling.  Mutations are visible to the sender:

- **In-process**: receiver and sender share memory; writes are
  immediately visible.  This is the natural TLM `b_transport`
  pattern — caller hands a payload to a target, the target writes
  the response_status (and, for reads, fills the data buffer), the
  caller reads them on return.
- **Cross-address-space**: the bridge round-trips the carrier.
  Sends the carrier on the wire, blocks awaiting the receiver's
  reply (which carries the post-mutation state of the data region),
  applies that reply to the sender's original carrier, then unblocks
  the sender.  The user code on either side is unchanged from the
  in-process case.

This is **not** a separate "request-response" layer above carriers.
It is part of the carrier mechanism: a single transmission may
both carry data and receive mutations.  The standard guarantees
mutations are visible.  How a binding implements that — synchronous
blocking, polling, async callbacks — is binding policy.

```
In-process:                       Cross-process:

initiator   target                initiator   bridge_A   bridge_B   target
   │           │                     │           │          │         │
   ├──carrier─▶│                     ├──carrier─▶│          │         │
   │      (mutates                   │           ├───wire──▶│         │
   │       fields)                   │ (blocked) │          ├─carrier▶│
   │           │                     │           │          │   (mutates
   │◀── ret ───┤                     │           │          │    fields)
   │                                 │           │          │◀── ret ─┤
   (sees mutations)                  │           │◀──wire───┤
                                     │ (applies  │          │
                                     │  to orig) │          │
                                     │◀── ret ───┤          │
                                     │
                                     (sees mutations)
```

### 8.2 Connections are bidirectional

A connection between two nodes carries traffic in both directions.
Either side MAY initiate a carrier on the connection at any time.
The "initiator" / "target" labels are *per-call*, not per-connection.

This supports without any extra mechanism:

- **Callbacks**: a target, mid-handling, builds a carrier and sends
  it back along the connection — the original initiator now plays
  receiver.
- **Wake-ups / interrupts**: a target with no current call to handle
  proactively sends a carrier to the initiator — async event.
- **Phased protocols**: each phase is a carrier (or a status update
  on the same mutated carrier); the layout `id` stays the same,
  status fields advance through values.
- **Full-duplex streams**: both sides can be sending carriers
  simultaneously; the binding's transport handles concurrency.

### 8.3 Per-field mutability and bridge behaviour

A field's `mutable` flag in the meta is **advisory** for v0.1.

- A bridge MAY ignore the flag and round-trip the entire data region.
  This is the simplest implementation.  Bandwidth doubles for
  mutating calls but is fine for most use cases.
- A bridge MAY use the flag to send back only mutable fields,
  reducing wire bandwidth.  Bridges that do this MUST still preserve
  the visibility of every mutation a receiver makes (i.e. the flag
  is a contract the sender side accepts; the receiver may not write
  to non-mutable fields, but if it does, those writes are not
  guaranteed to round-trip).

### 8.4 Signalling falls out of the model

What we earlier discussed as a separate "signalling" concern is just
the model above:

- **A "please wait" response**: the target mutates a status field
  in the carrier to mean "in progress" and returns; the initiator
  polls or waits for a follow-up carrier with status "complete".
- **An interrupt**: the target sends a fresh carrier on its
  connection back to the initiator at any time.
- **A simulation-state change ("now at time T")**: a node sends a
  carrier whose layout describes time information.  Recipients
  whose ports are subscribed to this layout receive it; others do
  not.

All carriers, all the same mechanism.  Signalling is not a separate
sub-protocol.

### 8.5 TLM b_transport over carriers

The `b_transport(payload, delay)` semantic — a single
`tlm_generic_payload` mutated by the target to carry both request
and response — maps onto the carrier mechanism cleanly:

1. The SystemC FSS wrapper receives a local `tlm_generic_payload &gp`.
   It builds a carrier whose data region IS `gp` (or a layout that
   reflects `gp`'s fields by offset, including pointer fields with
   `fss:local-ptr`).
2. Mutable fields in the carrier's meta:
   - `response_status` (mutable: true)
   - `dmi_allowed` (mutable: true)
   - `data_ptr` itself: not mutable (the pointer doesn't change)
   - The bytes pointed to by `data_ptr`: mutability depends on
     transaction direction.  For reads, the receiver writes those
     bytes; the bridge MUST round-trip them.  For writes, the
     receiver reads them; round-trip not strictly needed.  v0.1
     bridges round-trip unconditionally; later versions may
     optimise based on transaction direction.
3. The wrapper passes the carrier to the bound target (in-process)
   or transmits it over a bridge (cross-process).
4. After the call returns, the wrapper extracts mutations from the
   data region and ensures they are visible on `gp` (in-process,
   they already are; cross-process, the bridge has applied them).

In-process this is essentially zero overhead: the carrier's data
region IS `gp`'s memory.  Cross-process it's the standard
TLM-over-network round-trip, but the user code is identical.

### 8.6 Correlation across multiple in-flight calls

When a binding allows multiple in-flight calls on the same connection,
it MAY use the `correlation_id` field defined in
`fss-community:orchestration` to pair carriers with their responses.
The carrier mechanism does not define correlation — that's a binding
concern.  Synchronous bindings (one call at a time, blocking) don't
need it; async bindings do.

---

## 9. Universality — one mechanism for everything

The carrier mechanism is the substrate FSS uses for **all**
interactions, not just transactional bus traffic.  This includes:

- **Bus transactions**: TLM, AXI, CAN, CHI, custom buses.
- **Configuration**: get-parameter, set-parameter, query-database.
- **Configuration-database queries**: enumerate, search, traverse.
- **Lifecycle**: initialise, start, stop, finalise, snapshot.
- **Discovery**: manifest exchange, port enumeration.
- **Time / synchronisation**: simulation time advances, wait points,
  sync barriers.
- **Simulation state**: pause, step, resume, reset, save, restore.
- **Signalling**: interrupts, wake-ups, "data ready", "buffer full".
- **Vendor extensions**: anything a vendor wants to add.

Every one of these is a carrier.  The differences live entirely in
the layout (which `id` is in use) and in what bindings do with the
carriers.  The carrier mechanism does not distinguish "transactions"
from "events" from "queries"; that's the binding's concern.

The richness of FSS comes from the layouts community packages
publish, not from the standard enumerating communication patterns.
The standard's job is to make sure the substrate is simple, fast,
and uniform; everything else emerges.

This is why the carrier wire form must be:

- **Cheap** — used millions of times per second on hot paths
- **Uniform** — the same shape regardless of what's inside
- **Mutable** — supports request-response without a separate layer
- **Bidirectional** — supports callbacks, signals, full-duplex
- **Self-describing (via meta)** — supports discovery and forwarding

Each of these properties traces directly to a use case from the list
above.  Skipping any of them would either close off a category of
interaction or force users to invent their own mechanism on the side.

> **Spec language to use:** *"The carrier mechanism is the unit of
> communication for all FSS interactions: transactions, configuration,
> lifecycle, signalling, discovery, vendor extensions.  Standards built
> on FSS define layouts (and their canonical ids) for the patterns
> they need.  This standard does not enumerate communication patterns
> — they emerge from the layouts community packages publish."*

---

## 10. What FSS carriers do not express

These limitations are deliberate.  The standard SHOULD include this
list verbatim in `spec/02-carrier-mechanism.md`.

- **No arbitrary-precision numbers.**  BigInt, decimals, big floats.
  Encode as `raw` and document outside FSS.
- **No variable-length scalars.**  No varints; each scalar has fixed width.
- **No native arrays of non-byte types.**  A `u32[16]` is `raw` of 64
  bytes; receivers reinterpret.  Use `array` future encoding or
  `sub-carrier` for richer cases.
- **No timestamps as first-class types.**  Use `u64` of nanoseconds (or
  any agreed unit), document the convention.
- **No optional fields in a layout.**  A field is either in the layout
  or it isn't.  Two senders with optional shapes use two different
  layouts (different `id`s).
- **No tagged unions / variants.**  Use a discriminator field plus a
  `sub-carrier` whose `id` is the variant tag.
- **No cyclic references.**  Sub-carriers are trees, not graphs.
- **No portable pointers.**  `fss:local-ptr` is process-local; bridges
  translate to a portable form during serialisation.
- **No native typed collections** (lists, sets, maps).  Use sub-carriers.

The point: FSS carriers express **transactional messaging with
predictable wire shapes** — like the traffic on a hardware bus.  Not
general data interchange, not high-density typed streams, not RPC with
rich types.  Use CBOR / Arrow / gRPC for those needs.

---

## 11. Worked example: TLM-2.0 generic payload

### 11.1 In-proc layout (fast path)

The carrier's data region is laid out to match `tlm_generic_payload`'s
member ordering (or a defined subset thereof).  Pointer fields use
`fss:local-ptr` so a bridge can serialise them when needed.  Fields
the target may write are marked `mutable: true`.

```
fss-meta-field entries (the meta CBOR document):

{ qname: "tlm/address",          version: "0.1.0",
  encoding: "u64",        byte_offset:  0, byte_size: 8 }

{ qname: "tlm/command",          version: "0.1.0",
  encoding: "u32",        byte_offset:  8, byte_size: 4 }

{ qname: "tlm/data_length",      version: "0.1.0",
  encoding: "u32",        byte_offset: 12, byte_size: 4 }

{ qname: "tlm/data_ptr",         version: "0.1.0",
  encoding: "fss:local-ptr",
  byte_offset: 16, byte_size: 8,
  attrs: { "length_at": 12 } }
  -- the bytes pointed to are mutable for read transactions; the
     pointer itself is not.  Bridges round-trip the pointed-to bytes
     unconditionally in v0.1.

{ qname: "tlm/byte_enable_length", version: "0.1.0",
  encoding: "u32",        byte_offset: 24, byte_size: 4 }

{ qname: "tlm/byte_enable_ptr",  version: "0.1.0",
  encoding: "fss:local-ptr",
  byte_offset: 28, byte_size: 8,
  attrs: { "length_at": 24 } }

{ qname: "tlm/streaming_width",  version: "0.1.0",
  encoding: "u32",        byte_offset: 36, byte_size: 4 }

{ qname: "tlm/dmi_allowed",      version: "0.1.0",
  encoding: "bool",       byte_offset: 40, byte_size: 1,
  mutable: true }

{ qname: "tlm/response_status",  version: "0.1.0",
  encoding: "u32",        byte_offset: 44, byte_size: 4,
  mutable: true }
```

`data_size` = 48 bytes (the in-memory `tlm_generic_payload` shape, modulo
extensions).  An in-proc receiver matching this `id` casts data_ptr to
`tlm_generic_payload *` and dispatches natively.  Zero copying.

After the receiver returns, the initiator reads the mutated
`response_status`, `dmi_allowed`, and (for read transactions) the
bytes at `data_ptr`.  All three were written by the receiver; the
initiator sees them directly because in-proc memory is shared.

### 11.2 Wire layout (cross-address-space)

A bridge serialising the in-proc carrier produces a *derived* wire
layout.  `fss:local-ptr` fields are replaced with inline byte sequences:

```
{ qname: "tlm/address",      ... encoding: "u64",  byte_offset: 0, ... }
{ qname: "tlm/command",      ... encoding: "u32",  byte_offset: 8, ... }
{ qname: "tlm/data_length",  ... encoding: "u32",  byte_offset: 12, ... }
{ qname: "tlm/data",         ... encoding: "raw",
                                  byte_offset: 16, byte_size: <m_data_length> }
... (similar for byte_enables) ...
{ qname: "tlm/streaming_width",  ... encoding: "u32", ... }
{ qname: "tlm/dmi_allowed",  ... encoding: "bool",  ... }
{ qname: "tlm/response_status",  ... encoding: "u32", ... }
```

Now `data_size` depends on the actual transaction's `m_data_length` —
the wire carrier is variable-size.  This is fine: `data_size` is in
the header; transports know how many bytes to send/receive.

The wire `id` is a *different* hash (the meta is different — `raw` vs
`fss:local-ptr`).  A bridge translating in-proc → wire produces the
new id automatically.

### 11.3 Bridge translation (step-by-step)

A bridge serialising a TLM in-proc carrier for a wire transport:

1. Examine the in-proc meta.  For each field:
   - If encoding is in `fss:local-*`: this field's bytes refer
     elsewhere; expand it.
   - Otherwise: copy bytes verbatim from in-proc data to wire data at
     the same (or relocated) offset.
2. For each `fss:local-ptr` field:
   - Read its `length_at` attr → companion field's offset
   - Read u32/u64 from companion field → length L
   - Dereference the local pointer → source bytes
   - Append L bytes to the wire data region
   - Replace the field's encoding in the wire meta with `raw`,
     adjust its byte_offset and byte_size to point at the inlined bytes
3. Re-canonicalise the wire meta as CBOR; compute new `id`
4. Construct wire carrier: header (5 words, with offsets where
   pointers were), wire meta, wire data.  Transmit.

Reverse on receive:
1. Parse wire meta.
2. For each `raw` field that the in-proc layout would express as
   `fss:local-ptr`: allocate a buffer of `byte_size` bytes, copy from
   wire data, set in-proc data's pointer field to that buffer's address,
   set in-proc data's length companion field to `byte_size`.
3. Hand the in-proc carrier (with the original local-form `id`) to
   the local receiver.

Bridges are entirely generic — they use only the meta to decide
behaviour.  No domain knowledge required.

---

## 12. Implementation plan

### 12.1 Current state

**Phase A complete** (`096afc5`):
- `fss-runtime-c/include/fss/intern.h`, `intern.c` — qname interning,
  thread-safe open-addressed hash table.
- `fss-runtime-c/include/fss/layout.h`, `layout.c` — layout type
  with content-addressable id (FNV-1a-64 of canonical CBOR meta
  bytes), in-memory field array AND cached CBOR bytes, builder API,
  CBOR encode/decode using existing tinycbor.
- `fss-runtime-c/include/fss/carrier.h`, `carrier.c` — 5-word header
  (id, data_ptr, data_size, meta_ptr, meta_size).  `_Static_assert`
  verifies sizeof == 40.
- The in-proc benchmark Variant D measures **5.6 ns/call** with the
  full carrier mechanism — 16× faster than the pre-filled bag.

**Phase A.2 complete** (`5287ba6`):
- `mutable` flag added to layout-field struct and CBOR encode/decode.
- Closed set of standard encoding tags as `FSS_ENC_*` constants.
- `fss:local-ptr` encoding tag and `fss_layout_builder_add_local_ptr()`
  with `length_at` companion field reference.
- `attrs` map encoded in canonical CBOR.

**Phase B.1 complete** (`5287ba6`):
- `fss_carrier_to_wire()` / `fss_carrier_from_wire()` bridge translator.
- Wire layout: 40-byte header, then data bytes (with pointer fields
  patched to wire-offsets), then inlined `fss:local-ptr` regions,
  then meta bytes.
- Pointer fields are followed during serialisation; their pointed-to
  bytes are inlined at the end of the wire blob.
- Reconstruction reverses this on receive.

**Phase B.2 complete** (`b6ef823`):
- `examples/fmi-binary/fmi_shell.c` — receives carrier wire bytes
  via `fmi3SetBinary`, decodes the layout from the embedded meta
  (fully self-describing — no out-of-band schema), reconstructs an
  in-proc carrier via `fss_carrier_from_wire`, calls the plugin's
  `carrier_handler`, serialises the response carrier via
  `fss_carrier_to_wire`, returns via `fmi3GetBinary`.
- `benchmarks/bench_fmi.c` — master builds a carrier with the
  canonical bench-tlm layout, serialises with `fss_carrier_to_wire`,
  delivers via `fmi3SetBinary`, collects the response via
  `fmi3GetBinary`.
- Result: ~2.7-2.8 µs/call (~360 K/s) — within noise of the prior
  bag-CBOR-via-FMI path, but now full carrier semantics throughout
  (id-based dispatch on the receive side, layout-described data,
  no strcmp on the hot path).
- The `fmi_shell.c` receive code is fully generic — it decodes
  whatever layout arrives in the wire bytes without prior knowledge.
  This is the canonical demonstration of the self-describing wire
  form working through a real cross-binding boundary.
- The lifecycle commands (initialise/start/stop) in `fmi_shell.c`
  still use the bag-based control path; that migration is part of
  Phase C (deferred).

**Phase A.2 in `orch_layouts.h`** (`b6ef823`):
- `fss-runtime-c/include/fss/orch_layouts.h` — canonical singleton
  layouts for lifecycle commands (initialise/start/stop/finalise),
  status responses, and connect-port.  Header-only — each TU builds
  the layout once via `fss_layout_builder` and gets the same
  content-addressable id as every other TU.
- These are the building blocks for Phase C (orchestration via
  carriers).  Not yet wired into any plugin or orchestrator.

**Phase D-partial complete** (`ca19a20`):
- `fss-runtime-c/include/fss/fast-path-tlm.h` and `src/fast-path-tlm.c`
  deleted — carriers fully subsume them.
- `mem_plugin.c`, `fss_sc_wrapper.h`, `fss_sc_fmi_wrapper.h`,
  `bench_inproc.c`, `bench_fmi.c`, `bench_tlm_native.cpp` all cleaned
  up to remove fast-path-delegate code paths and probes.
- All examples and benchmarks still build and run; the carrier path
  remains the preferred hot path in the SystemC wrapper.
- The bag mechanism (`fss/bag.{h,c}`) is retained — still used by
  legacy code paths pending Phase B.2/B.3/C migration.

**Phase E complete** (`ff29c01`):
- `cddl/fss-carrier.cddl` — normative grammar.
- `spec/02-carrier-mechanism.md` — full normative spec (carrier
  mechanism, encoding catalogue, mutation, directionality, limitations).
- `README.md` — model paragraph rewritten around carriers.
- `slides/fss-overview.md` — carrier mechanism throughout, new
  topology slide, new mutation/bidirectionality slide, perf table
  simplified to show the 5.6 ns carrier number.

**Phases B.3, C, D-full — DEFERRED.**

These phases are mechanical migration of existing code:

- **B.3** — Zenoh peer migration.  `examples/tlm-pingpong/zenoh_helpers.{h,c}`
  exposes a bag-based `fss_pp_query` / `fss_pp_serve` API.  Migrating
  means either changing this API to take wire bytes (and
  callers serialise via `fss_carrier_to_wire`), or adding a parallel
  `fss_pp_query_bytes` / `fss_pp_serve_bytes` API.  Bench
  measurements for cross-process Zenoh are dominated by network
  RTT (~100 µs); the bag-vs-carrier difference would be invisible
  there but the migration is needed for clean Phase D-full cleanup.
- **C** — Orchestration migration: lifecycle, connect-port, peer-ref
  become carriers.  The canonical layouts are now defined in
  `fss/orch_layouts.h` (built in Phase B.2 work).  What remains:
    - Add carrier-based control dispatch to `cpu_plugin.c` and
      `mem_plugin.c` (alongside the existing bag-based one)
    - Migrate `orchestrator.c` to send carriers for lifecycle and
      connect-port via the plugin's `carrier_handler`
    - Update `fss_plugin.h` to optionally take a bootstrap carrier
- **D-full** — Cleanup: delete `fss/bag.{h,c}`, `fss/cbor.h`, and
  the typed-accessor headers (`basics.h`, `discovery.h`,
  `orchestration.h`, `tlm-fields.h` — these all sit on bags).  This
  is blocked on B.3 and C: every place that uses bags must migrate
  first.  `fss/fast-path-tlm.{h,c}` already deleted (Phase D-partial).

The existing examples and benchmarks (including
`examples/in-proc-plugin/orchestrator.c`, the FMI shell, the Zenoh
peer, the SystemC wrappers) continue to use the legacy bag and
fast-path machinery.  This is technical debt that doesn't block the
spec — the standard now describes carriers as canonical, and the
runtime supports them — but it does mean the examples will need
updating when someone picks this work up.

A reasonable next session would tackle Phase B.2 first (FMI is
architecturally clearest), then B.3 (Zenoh), then C (orchestration),
then D (deletion of the legacy code paths).

### 12.2 Migration tasks (in dependency order)

**Phase A: align prototype with locked-in design**

1. Rename in carrier struct: `payload` → `data`, `layout` → `meta`,
   add explicit `meta_size`.  Update all callers
   (`bench_inproc.c`, `mem_plugin.c`, `fss_sc_wrapper.h`,
   `bench_systemc.cpp`, `examples/in-proc-plugin/include/fss_plugin.h`).
2. Reshape the carrier to 40 bytes exactly (5 × u64).  Drop the
   `payload_heap` flag — make it a separate "allocator" concern.
3. Migrate `fss_layout_t` to be both an in-memory representation AND
   serialisable to/from CBOR.  Add `fss_layout_encode_cbor()` /
   `fss_layout_decode_cbor()`.  Use the existing `tinycbor` dependency.
4. Recompute `id` over the canonical-CBOR meta bytes (currently it's
   over the in-memory field structure).
5. Update `fss_plugin_bench_tlm_layout()` to match the canonical TLM
   layout from §10.1 (currently a simplified 5-field layout used for
   the prototype).
6. Re-run benchmarks; verify in-proc carrier number remains in the
   5-10 ns range.

**Phase B: extend to other transports**

7. Implement the `fss:local-ptr` encoding in the layout-builder API,
   with attrs.  `tlm_generic_payload`'s `data_ptr` and `byte_enable_ptr`
   are the first consumers.
8. Implement the `mutable` flag in the layout-builder API and CBOR
   encoder/decoder.
9. Implement the bridge translator: a function in
   `fss-runtime-c/src/carrier.c` that takes an in-proc carrier and
   produces a wire carrier (with `fss:local-ptr` expanded to inline
   bytes), and the inverse.
10. Implement the **mutation-preserving round-trip** in bridges:
    - On send: serialise carrier, transmit, retain pointer to original
    - On receive of response: apply response's data region back into
      the original carrier (overwriting all bytes for v0.1; or only
      mutable fields if the bridge optimises)
    - Unblock the original sender's call
   This applies to TCP/Zenoh bridges and to FMI bridges (where
   the round-trip is fmi3SetBinary then fmi3GetBinary).
11. Migrate the SystemC↔FMI bridge (`examples/systemc-fmi/`) to use the
    carrier mechanism.  The FMU shell currently encodes/decodes CBOR
    bags inside fmi3SetBinary/GetBinary — replace with carriers,
    preserving mutation visibility.
12. Migrate the Zenoh peer (`examples/tlm-pingpong/`,
    `examples/systemc-fmi-zenoh/`) to send/receive carriers with
    mutation round-trip.
13. Update benchmarks: `bench_fmi.c`, `bench_zenoh.c`,
    `bench_systemc_fmi.cpp`, `bench_systemc_fmi_zenoh.cpp`.

**Phase C: orchestration migration**

14. Migrate orchestration commands (lifecycle, connect-port, peer-ref)
    to carriers.  Each command is a carrier with a specific `id` (a
    layout with no fields, or a small fixed layout) — the `id` *is*
    the command identity.
15. Update `examples/in-proc-plugin/orchestrator.c` and the
    `fss_inproc_endpoint_t` plumbing.

**Phase D: cleanup**

16. Delete `fss-runtime-c/include/fss/bag.h`, `src/bag.c`, and all
    bag-using code.  This affects most existing examples; they all
    need to be on carriers by this point.
17. Delete `fss-runtime-c/include/fss/fast-path-tlm.h`,
    `src/fast-path-tlm.c`, and the fast-path-delegate machinery in
    the SystemC wrapper.
18. Drop the `FSS_DISABLE_FAST_PATH` and `FSS_DISABLE_CARRIER` env vars
    (no longer needed; carriers are the only mechanism).

**Phase E: documentation**

19. Rewrite `cddl/fss-bag.cddl` → `cddl/fss-carrier.cddl` with the
    new normative grammar (§5).  Delete the bag CDDL.
20. Rewrite `spec/02-bag-mechanism.md` → `spec/02-carrier-mechanism.md`
    using this design doc as source.  Other spec docs that
    reference "bag" need to be updated (search for "bag" in `spec/`).
21. Update `interface-examples/*.cddl` to reflect carrier-based usage
    (the descriptors stay; only the wrapping changes from "bag" to
    "carrier").
22. Update `README.md` and `REPORT.md` to use carrier terminology.
23. Update slides (`slides/fss-overview.md`):
    - Replace "bag" sections with "carrier" sections
    - Drop the "fast-path delegate" slides — no longer a separate
      concept
    - Update the encoding-spectrum slide to show the closed set + attrs
    - Add a "topology" slide explaining nodes / ports / connections
      (a separate request from earlier)
    - Add a slide explaining mutation and bidirectionality
    - Update the perf table with new measurements
24. Update community packages (`interface-examples/`) to use the
    carrier-form examples.

### 12.3 Tests / benchmarks to update

- `bench-inproc` — already has Variant D; verify against new carrier shape
- `bench-systemc` — already has carrier path; verify
- `bench-fmi` — needs updating after Phase B
- `bench-zenoh` — needs updating after Phase B
- `bench-systemc-fmi` — needs updating after Phase B
- `bench-systemc-fmi-zenoh` — needs updating after Phase B
- `bench-tlm-native`, `bench-tlm-fss` — TLM socket pass-through; should
  keep working unchanged (it's pure SystemC, FSS only orchestrates)
- `test-cbor` — keep, but it currently tests bag CBOR encoding; rewrite
  to test meta CBOR encoding

### 12.4 Files affected at a glance

```
fss-runtime-c/
  include/fss/bag.h                  -- DELETE
  include/fss/fast-path-tlm.h        -- DELETE
  include/fss/cbor.h                 -- KEEP (used for meta encoding)
  include/fss/carrier.h              -- REWRITE (5-word, new naming)
  include/fss/layout.h               -- REWRITE (CBOR encode/decode)
  include/fss/intern.h               -- KEEP
  include/fss/basics.h               -- UPDATE (carrier-shaped)
  include/fss/discovery.h            -- UPDATE
  include/fss/orchestration.h        -- UPDATE
  include/fss/tlm-fields.h           -- UPDATE
  src/bag.c                          -- DELETE
  src/fast-path-tlm.c                -- DELETE
  src/cbor.c                         -- KEEP, repurpose
  src/carrier.c                      -- REWRITE
  src/layout.c                       -- REWRITE
  src/intern.c                       -- KEEP
  src/basics.c, discovery.c,
    orchestration.c, tlm-fields.c    -- UPDATE
  tests/test_cbor.c                  -- REWRITE

examples/
  in-proc-plugin/include/fss_plugin.h   -- UPDATE (carrier ABI only)
  in-proc-plugin/mem_plugin.c           -- REWRITE (drop fast-path,
                                           drop bag handler)
  in-proc-plugin/cpu_plugin.c           -- REWRITE (carriers only)
  in-proc-plugin/orchestrator.c         -- REWRITE (carriers for
                                           lifecycle, connect-port)
  qbox-systemc/fss_sc_wrapper.h         -- REWRITE (carrier-only;
                                           drop bag, drop fast-path)
  qbox-systemc/testbench.cpp            -- UPDATE
  fmi-binary/fmi_shell.c                -- REWRITE (carriers in
                                           fmi3SetBinary/GetBinary)
  fmi-binary/master.c                   -- UPDATE
  systemc-fmi/fss_sc_fmi_wrapper.h      -- REWRITE
  systemc-fmi/testbench.cpp             -- UPDATE
  systemc-fmi-zenoh/fss_sc_zenoh_wrapper.h  -- REWRITE
  systemc-fmi-zenoh/fmi_host.c          -- REWRITE
  systemc-fmi-zenoh/sc_initiator.cpp    -- UPDATE
  tlm-pingpong/cpu0_main.c, mem0_main.c, root.c, zenoh_helpers.c
                                         -- REWRITE

benchmarks/
  bench_inproc.c                      -- DROP heap+pre-filled+fast-path
                                         variants, keep carrier
  bench_systemc.cpp                   -- UPDATE
  bench_fmi.c                         -- REWRITE
  bench_zenoh.c                       -- REWRITE
  bench_systemc_fmi.cpp               -- REWRITE
  bench_systemc_fmi_zenoh.cpp         -- REWRITE
  bench_tlm_native.cpp                -- KEEP unchanged
  bench_common.h                      -- KEEP

cddl/
  fss-bag.cddl                        -- DELETE
  fss-carrier.cddl                    -- CREATE (the normative grammar)

spec/
  01-introduction.md                  -- UPDATE terminology
  02-bag-mechanism.md                 -- REPLACE with 02-carrier-mechanism.md
  03-descriptor-mechanism.md          -- UPDATE
  04-conventions.md                   -- UPDATE
  05-conformance.md                   -- UPDATE (new conformance corpus)
  06-versioning.md                    -- UPDATE

interface-examples/
  *.cddl                              -- KEEP (descriptors don't change)
  README.md                           -- UPDATE for carrier wrapping

slides/
  fss-overview.md                     -- MAJOR REWRITE
  theme.css                           -- KEEP

README.md, REPORT.md                  -- UPDATE
```

### 12.5 Out of scope

- **Multi-language runtimes.**  This redesign is C-runtime-only.
  Rust/Python ports come later.
- **Codegen.**  `fss-gen-typed-c` currently generates typed accessors
  for bags.  After this redesign it would generate carrier-builder
  helpers (fixed offsets, attrs, etc.).  Defer until C runtime is solid.
- **Wire-form layout caching across messages.**  A transport optimisation
  where the sender omits the meta on subsequent messages of the same
  layout, the receiver requests it back if missing.  Mentioned in §4
  but explicitly not part of v0.1.

---

## 13. Glossary

| Term | Meaning |
|------|---------|
| **carrier** | The unit of FSS communication.  5-word header pointing at meta and data regions. |
| **id** | First 8 bytes of the carrier header.  FNV-1a-64 of the canonical CBOR meta.  Content-addressable. |
| **data** (region) | Raw bytes of the transmitted content.  Interpreted via meta. |
| **meta** (region) | CBOR-encoded description of how to interpret data. |
| **layout** | Synonym for meta in some contexts; the *meaning* described by the meta. |
| **field** | One named-and-typed slice of the data region; described by one entry in the meta's array. |
| **qname** | A field's identity.  Reverse-DNS namespaced. |
| **encoding tag** | A string identifying how to interpret a field's bytes.  Drawn from a well-defined namespace (`fss:*`, `tlm:*`, `com.acme:*`, etc.). |
| **attrs** | Optional CBOR map on a meta-field carrying encoding-specific parameters (e.g., `length_at` for `fss:local-ptr`). |
| **external-reference encoding** | An encoding tag (typically `fss:local-*`) whose field's bytes refer to data living outside the data region.  Bridges expand these on serialisation. |
| **bridge** | A node that translates carriers between transports.  Generic — uses only the meta to decide what to do. |
| **sub-carrier** | An encoding tag indicating a field's bytes are themselves a complete carrier. |
| **derived structure** | A user-defined wrapper struct holding a carrier header followed by inline storage for data and meta — enables zero-allocation hot loops. |
| **dispatch** | Receiver behaviour: branching on `id` to choose a code path.  One-load operation. |
| **mutation** | Receiver writing into a carrier's data region.  Visible to sender (in-process directly; cross-process via bridge round-trip). |
| **mutable** | Optional per-field annotation in the meta indicating the receiver may write to that field.  Bridges may use this for wire-efficiency. |
| **connection** | A bidirectional communication channel between two nodes.  Either side may initiate carriers on it. |
| **port** | A named endpoint on a node.  Carriers flow into / out of ports.  Ports may be unidirectional or bidirectional depending on the binding. |
