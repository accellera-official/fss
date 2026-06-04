# 02 — Field types (CDDL flat-layout profile)

A carrier's data region is a flat byte buffer.  Each atom occupies a
fixed `[byte_offset, byte_offset + byte_size)` span.  This document
defines how a field's **type** — authored as a CDDL fragment in the
atom's `wire` field (see [03-atoms.md](03-atoms.md)) — maps to those
bytes, plus the three flat-layout constructs CDDL cannot express.

FSS reuses CDDL (RFC 8610) for the data-model type and CBOR (RFC 8949)
for the meta; it does not invent a type vocabulary.  CDDL describes
values, not byte layout (RFC 8610 §2.2.3 — *"CDDL does not provide any
language means to restrict the choice of serialization variants"*).
The byte mapping below is the FSS contribution.

## CDDL profile

An atom's `wire` MUST be one of the following CDDL fragments.  The set
is closed: a conforming compiler rejects anything else.

| `wire` (CDDL)   | bytes                    | data-region interpretation                                                               |
|-----------------|--------------------------|------------------------------------------------------------------------------------------|
| `uint`          | `byte_size` (REQUIRED)   | unsigned integer, little-endian; width fixed by the composition entry                   |
| `int`           | `byte_size` (REQUIRED)   | signed integer, two's-complement, little-endian; width fixed by the composition entry   |
| `uint .size N`  | N                        | unsigned integer, little-endian; width fixed                                             |
| `int .size N`   | N                        | signed integer, two's-complement, little-endian; width fixed                            |
| `float32`       | 4                        | IEEE 754 binary32, little-endian                                                         |
| `float64`       | 8                        | IEEE 754 binary64, little-endian                                                         |
| `bool`          | 1                        | `0` is false; any non-zero byte is true                                                  |
| `bstr`          | `byte_size` (REQUIRED)   | opaque byte sequence                                                                     |
| `tstr`          | `byte_size` (REQUIRED)   | UTF-8; need not be NUL-terminated                                                        |

**Width-agnostic role types.** Plain `uint` and `int` (without `.size`) are
**width-agnostic**: the byte width is not fixed by the atom but is REQUIRED in
the composition entry's `byte_size`.  This lets one shared role atom serve
different widths per carrier — for example `txn::Locator` is `byte_size 8` in
TLM (a 64-bit memory address) and `byte_size 4` in a CAN frame (a 32-bit
message id), under the same qname.  Use `uint .size N` / `int .size N` only
when the width is an intrinsic property of the field, not of the protocol.

`.size N` constrains an integer's value range in CDDL (RFC 8610 §3.8.1);
FSS additionally fixes `N` as the field's exact width in the data region
(the idiom of RFC 8610's own `audio_sample = uint .size 3` example).
`bstr`, `tstr`, `uint`, and `int` are variable-width — the meta entry MUST
carry an explicit `byte_size`.

## Deferred enum encoding

An atom MAY declare `default_encoding: { Meaning: wire_value, ... }` — the
shared *meaning vocabulary* plus a canonical wire encoding.  A composition
entry MAY override with `encoding: { ... }` to match a foreign struct's exact
byte values while keeping the shared meaning names.  The **effective encoding**
(override if present, else `default_encoding`) is recorded in the carrier
meta — making the carrier self-describing — and therefore contributes to the
carrier id.

Two carriers that share an atom's meaning names but differ in wire encoding are
still bridgeable: a bridge translates through the meaning names without loss.

Example: `txn::Operation` declares `default_encoding: { Read: 0, Write: 1,
Ignore: 2 }`.  The CAN frame composition overrides to `encoding: { Write: 0,
Read: 1 }` to match the FMI-LS-BUS rtr byte value, while retaining the
`Read`/`Write` meaning vocabulary shared across protocols.

> **Reading the effective encoding.** A composition entry shows an
> `encoding:` only when it *overrides* the default, so a carrier that
> inherits (e.g. TLM keeps `txn::Operation`'s default) shows nothing in
> its `.jsonnet`.  The effective encoding is never absent from the
> *compiled meta*, though: the compiler always writes it in.  To see the
> resolved layout + encoding for any shape, run
> `tools/fss_compile.py <shape>.jsonnet` — it prints each field's offset,
> width, and effective `enc={…}`.  The source file is the delta from the
> atom's defaults; the compiled meta is the full truth.

## FSS layout constructs

Three constructs have no CDDL spelling.  They are named in the meta
entry's `layout` field (see [01-carrier.md](01-carrier.md) §Entry
shape), never in `wire`.

**`sub-meta`** is *not a data field*.  It is a meta-structural slot
whose value is a nested meta — a "sub-meta": a complete meta whose
entries describe further bytes in the carrier's **single** data region.
A sub-meta entry occupies no data-region bytes of its own; it has no
`wire`, `byte_offset`, or `byte_size`, and it is **excluded from the
parent meta's id** (see [01-carrier.md](01-carrier.md) §Identity).
`core::Extensions` is the canonical sub-meta; see
[04-protocols.md](04-protocols.md) §Extensions.

**`fss:local-ptr` / `fss:local-ptr-nul`** are in-process data-field
layouts: an 8-byte pointer to bytes *outside* the data region, valid
only when sender and receiver share an address space.  They override
the in-process byte representation of a field whose portable `wire`
type is `bstr` / `tstr`.

| `layout`             | bytes | wire   | interpretation                                                                  |
|----------------------|-------|--------|---------------------------------------------------------------------------------|
| `sub-meta`           | —     | (none) | nested meta describing more of the one data region; carries no data bytes; excluded from id. |
| `fss:local-ptr`      | 8     | `bstr` | pointer to bytes outside the data region; the companion atom named by `attrs.length_at` holds the length. |
| `fss:local-ptr-nul`  | 8     | `tstr` | as `fss:local-ptr`, but the pointed-to bytes are NUL-terminated.                |

## In-process pointer inlining

`fss:local-ptr` / `fss:local-ptr-nul` are valid only when sender and
receiver share an address space.  A wire transport that encounters one
MUST inline the pointed-to bytes, drop the `layout` field, and set
`byte_size` to the inlined length; the field reverts to its `wire` type
(`bstr` / `tstr`).  Inlining changes the carrier id — the wire form and
the in-process form are distinct carriers.

## Endianness

Multi-byte numeric fields are little-endian in the data region.
Bridging transports convert as required.
