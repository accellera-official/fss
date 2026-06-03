# 01 — Carrier

The **carrier** is the unit of FSS communication: a 40-byte header
referencing two byte regions — `data` (the payload) and `meta`
(a self-describing layout descriptor).

## Header

```c
typedef struct fss_carrier {
    uint64_t  id;
    void     *data_ptr;
    uint64_t  data_size;
    void     *meta_ptr;
    uint64_t  meta_size;
} fss_carrier_t;
```

`id` is at offset 0 so receivers can dispatch with one 8-byte load.
`data_ptr` and `meta_ptr` carry pointers in-process and offsets on
the wire — the same byte layout, two interpretations.

## Data region

`data_size` bytes pointed at by `data_ptr`.  The carrier mechanism
imposes no structure on this region; the meta describes which bytes
mean what.

## Meta region

`meta_size` bytes of canonical CBOR (RFC 8949 §4.2 deterministic
encoding) at `meta_ptr`.  The meta is a CBOR array; each element is
a CBOR map describing one atom's instance in the data region.

### Entry shape

Most entries describe one field in the carrier's single data region —
a **data-field entry**.  Such an entry MUST contain:

| key            | CBOR type | meaning                                                                            |
|----------------|-----------|------------------------------------------------------------------------------------|
| `qname`        | tstr      | Atom identifier (e.g. `"txn::Address64"`).  See [03-atoms.md](03-atoms.md).       |
| `version`      | uint      | Atom version (per its registration).                                               |
| `wire`         | tstr      | CDDL type fragment from the flat-layout profile in [02-encodings.md](02-encodings.md) (e.g. `"uint .size 8"`, `"bstr"`). |
| `byte_offset`  | uint      | Offset within the data region where this atom's bytes begin.                       |
| `byte_size`    | uint      | Number of bytes occupied in the data region.                                       |

One entry kind is the exception: a **sub-meta entry** (`layout` =
`"sub-meta"`, e.g. `core::Extensions`) carries a nested meta, not data.
It MUST contain `qname`, `version`, and `layout`; it MUST NOT contain
`wire`, `byte_offset`, or `byte_size`; and it MAY contain `submeta`
(the nested meta — a CBOR array of further entries describing more of
the **same** data region).  See [02-encodings.md](02-encodings.md)
§FSS layout constructs and [04-protocols.md](04-protocols.md)
§Extensions.

Each entry MAY contain optional attributes:

| key            | CBOR type | meaning                                                                       |
|----------------|-----------|-------------------------------------------------------------------------------|
| `layout`       | tstr      | FSS layout construct — `"sub-meta"` / `"fss:local-ptr"` / `"fss:local-ptr-nul"` (see [02-encodings.md](02-encodings.md)).  Absent ⇒ the `wire` type's natural byte mapping applies. |
| `submeta`      | array     | On a `sub-meta` entry only: the nested meta (a CBOR array of entries).         |
| `mutable`      | bool      | Field may be written by a receiver after construction.  Default `false`.      |
| `mutable_by`   | tstr      | `"initiator"` / `"target"` / `"either"`.  Role permitted to write.  These attributes are inherited from the atom registration (see [03-atoms.md](03-atoms.md)) and SHOULD NOT typically appear in meta entries.  They MAY appear when a protocol genuinely needs to override the atom's intrinsic value. |
| `read_by`      | tstr      | `"initiator"` / `"target"` / `"both"`.  Role expected to consume.  Inherited from atom; see `mutable_by` note. |
| `phase`        | tstr      | `"request"` / `"response"` / `"both"`.  Round-trip phase.  Inherited from atom; see `mutable_by` note. |
| `attrs`        | map       | Layout-specific parameters (e.g. `length_at` for `fss:local-ptr`).            |

The entry shape above describes the **wire-format meta** — the bytes
that appear in a carrier's meta region.  Each entry is self-describing:
a receiver can decode the data region using only the wire-format meta,
without consulting the atom registry.

A data-field entry's `byte_size` is always present; the compiler (e.g.
`fss_compile.py`) resolves it from the source-side declaration — from
the `wire` type's width for fixed-size CDDL (`uint .size N`, `float64`,
`bool`, …), or as the implicit 8 for `fss:local-ptr` / `fss:local-ptr-nul`
(= sizeof(void*) on 64-bit).  `bstr` and `tstr` are variable-width and
MUST carry an explicit `byte_size`.  (Sub-meta entries carry no
`byte_size` — they are not data fields.)

Protocol authors typically write a more compact **source-side
declaration** (a Jsonnet composition under `core_protocols/<name>/`) that
references atoms by qname.  A meta-builder expands this declaration
using the atom registry (see [03-atoms.md](03-atoms.md)) to produce
the wire-format meta described here.  The expansion is deterministic:
both ends of a binding produce byte-identical wire-format metas from
the same composition + registry, and therefore compute the same id.
See [04-protocols.md](04-protocols.md) for the source-side shape.

Entries are explicitly self-describing: **position in the meta array
does NOT determine layout**.  Atoms may be reordered or padded; layout
is governed by `byte_offset` + `byte_size`.  Two implementations that
derive both halves of an FSS link from the same atom composition
typically produce byte-identical metas, but the spec only requires
that they hash identically (see below).

## Identity

The carrier id is a 64-bit hash of the canonical CBOR meta_bytes:

```
id = hash(canonicalize(meta_bytes))
```

The hash function is to be standardised; **FNV-1a-64 is the working
candidate**.  All FSS implementations MUST use the same hash function
once selected, and MUST treat the id as opaque except for equality
comparison.

### Sub-meta exclusion (NORMATIVE)

When hashing a meta, any **sub-meta entry** (`layout` = `"sub-meta"`)
contributes its `qname`, `version`, and `layout` to the hash, but its
`submeta` value is **excluded** — treated as absent.  The rule applies
at every level (a sub-meta nested inside a sub-meta is excluded from its
own parent's hash in turn).

This stabilises the id under extension activity: the `core::Extensions`
sub-meta (see [04-protocols.md](04-protocols.md)) holds variable
extension content but does not perturb the parent's id.  An extensible
protocol (which carries the bare `core::Extensions` marker) still hashes
differently from a sealed one (which omits it).  Without the exclusion,
attaching extensions would change the id and break content-addressed
dispatch.

## Bind / send

An **endpoint** (see [05-abi-conventions.md](05-abi-conventions.md))
is a `{self, receive, peer}` triple.  A transport's `bind(local,
peer_locator)` resolves the peer locator ONCE and records the bound
peer on `local->peer`.  The peer is named at bind-time, never per-send.

A `send(endpoint, carrier)` is channel-based: it delivers one carrier
to the bound peer's receive function via `endpoint->peer`.  No
destination argument; no per-send lookup.  Carriers are mutable:
receivers MAY write fields marked `mutable: true`.  For round-trip
protocols, the same carrier travels back to the sender with mutated
bytes; for one-way protocols, the sender does not observe the carrier
after dispatch.
