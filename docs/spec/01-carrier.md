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
| `qname`        | tstr      | Atom identifier (e.g. `"txn::Locator"`).  See [03-atoms.md](03-atoms.md).       |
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

A data-field entry MAY also contain these optional keys:

| key            | CBOR type | meaning                                                                       |
|----------------|-----------|-------------------------------------------------------------------------------|
| `encoding`     | map       | Enum atoms only: the **effective** symbolic-name → wire-value map for this field (see [02-encodings.md](02-encodings.md) §Deferred enum encoding).  Present whenever the atom is an enum; it is the *physical* encoding this carrier uses, not the atom's default. |
| `layout`       | tstr      | FSS layout construct — `"fss:local-ptr"` / `"fss:local-ptr-nul"` (see [02-encodings.md](02-encodings.md)).  Absent ⇒ the `wire` type's natural byte mapping applies.  (`"sub-meta"` marks the sub-meta entry above, not a data field.) |
| `attrs`        | map       | Layout-specific parameters (e.g. `length_at` for `fss:local-ptr`).            |
| `serializable` | bool      | Present only when `false`: a wire transport drops this atom and re-hashes (see [02-encodings.md](02-encodings.md) §Atom attributes).  Absent ⇒ `true`. |
| `in_hash`      | bool      | Present only when `false`: transmitted but excluded from the carrier id (see [02-encodings.md](02-encodings.md) §Atom attributes, and §Identity below).  Absent ⇒ `true`. |

The sub-meta entry additionally MAY carry `submeta` (the nested meta, a
CBOR array of entries).

### What the meta carries — and what it does not (NORMATIVE)

The meta is the **physical** description of *this carrier's* bytes: where
each field sits (`byte_offset` / `byte_size`), how to decode it (`wire`,
`layout`, `attrs`), what its enum values mean here (`encoding`), and which
atom it is (`qname` / `version`).  A receiver can locate and decode every
field from the meta alone.

The atom's **documentation** — its prose `description` and its intrinsic
role/phase annotations (`mutable_by`, `read_by`, `phase`; see
[03-atoms.md](03-atoms.md)) — is NOT part of the meta and is never
transmitted.  It lives in the atom registry and is resolved by `qname`.
This holds even for an atom defined inline in a composition: only the
field's physical description travels, not its prose.  Keeping the meta to
the physical essentials is what stops a carrier description from expanding
into the full atom records it references.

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

### `in_hash` exclusion (NORMATIVE)

An entry with the attribute `in_hash: false` (see
[02-encodings.md](02-encodings.md) §Atom attributes) is **excluded from
the hash entirely** — treated as absent — even though it is still
transmitted in the meta.  This is the per-atom generalisation of the
sub-meta rule: it lets an atom be carried without making it
identity-defining (e.g. an extension field whose presence must not change
the carrier id).  So the id is the hash of the meta with every
`in_hash: false` entry dropped *and* every sub-meta `submeta` value
dropped.

(Conversely, a `serializable: false` atom — e.g. `core::TypeId` — is *not*
excluded: it is identity-defining, so the live form and the flat form a
transport derives from it have distinct ids.  See
[02-encodings.md](02-encodings.md) §core::TypeId.)

## Bind / send

An **endpoint** (see [05-abi-conventions.md](05-abi-conventions.md))
is a `{self, receive, send, send_ctx}` quad.  `receive` is the inbound
delivery callback, installed by the artefact that owns the endpoint.
`send` / `send_ctx` are the outbound channel, installed by the transport
at `bind` time.

A transport's `bind(local, peer_locator)` resolves the peer locator
ONCE and installs the outbound channel on `local` — `local->send` and
`local->send_ctx`.  The peer is named at bind-time, never per-send.
For an in-process 1:1 bind this is the identity wiring
`local->send = peer->receive; local->send_ctx = peer->self`, so the
transport leaves the steady-state path entirely.

Thereafter a model delivers one carrier with the installed callback —
`local->send(local->send_ctx, carrier)` — a single indirect call, no
destination argument and no per-send lookup.  Carriers are mutable:
a receiver MAY write a field whose atom role permits it (`mutable_by`;
resolved by qname from the registry).  For round-trip protocols
the same carrier returns to the sender with mutated bytes; for one-way
protocols the sender does not observe the carrier after dispatch.  A
`send` of `NULL` means the endpoint is unbound (`FSS_SEND_UNBOUND`).

For occasional point-to-point traffic with no standing channel — e.g.
lifecycle pings to the `fss/sim` standard endpoint — a transport also
offers `send_to(peer_locator, carrier)`: a one-shot resolve-and-deliver
that installs nothing.  There is no `transport->send` verb; bound-channel
delivery is the installed callback, not a transport call.  See
[05-abi-conventions.md](05-abi-conventions.md) for the full ABI.
