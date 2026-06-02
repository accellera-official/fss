# FSS Specification — The Bag Mechanism

Normative companion to `../cddl/fss-bag.cddl`.

## The bag

An FSS bag is an ordered, self-describing list of fields.  A bag is the
**only** message shape FSS defines.  All FSS interactions — TLM
transactions, configuration, events, control, lifecycle, discovery —
are bags carried over a transport.

The bag's CDDL definition is in `../cddl/fss-bag.cddl`.  In words:

```
bag = {
    schema-version : optional string  ("0.1.0" if absent),
    fields         : ordered list of bag-fields,
}

bag-field = {
    qname    : string  ("<package>/<type>"),
    version  : string  (semver-style),
    encoding : encoding-tag,
    bytes    : byte string,
    short-id : optional uint  (transport hint),
}
```

## Wire encoding

Bags MUST be encoded as CBOR (RFC 8949) on the wire and at rest.

CBOR was chosen because:

- It is self-describing enough to round-trip without prior schema
  knowledge.
- It is the natural pairing for CDDL.
- It has small, embedded-friendly encoders/decoders in every relevant
  language.
- It supports byte strings natively, which the bag mechanism relies on
  heavily for opaque field payloads.

Transports that do not natively use CBOR adapt at their boundary; see
`../design/06-non-cbor-transports.md`.

## Field semantics

### `qname`

A globally unique identifier for a descriptor of the form

```
<package-name>/<type-name>
```

The package name follows the CDDL package conventions in
`03-descriptor-mechanism.md`.  Examples:

```
fss-community:basics/identity
fss-community:basics/time
fss-community:tlm-fields/address
myvendor:axi-extra/cache-attr
```

`qname` MUST be present, MUST be a non-empty UTF-8 string, and MUST
contain exactly one forward-slash separating the package name from
the type name.

### `version`

The version of the package the descriptor lives in, semver-style
(`MAJOR.MINOR.PATCH`).  Receivers MAY:

- Accept a version exactly matching their compiled-in expectation.
- Accept a different patch or minor version subject to the package's
  documented evolution rules.
- Refuse a different major version.
- Forward the field unchanged regardless of version match.

If receivers cannot decode a field due to version skew, they SHOULD
either drop the field with a warning or pass it through to downstream
consumers untouched (forwarding semantics).

### `encoding`

How to interpret `bytes`.  Standard values:

| Value           | Interpretation                                          |
|-----------------|---------------------------------------------------------|
| `"cbor"`        | CBOR encoding of the type identified by `qname`         |
| `"sub-bag"`     | CBOR encoding of an `fss-bag` (recursive)               |
| `"raw"`         | Opaque application bytes — descriptor documents shape   |
| `"utf-8"`       | UTF-8 text                                              |
| `"packed-le"`   | Packed binary, little-endian, layout per CDDL field order |
| `"packed-be"`   | Packed binary, big-endian, layout per CDDL field order  |
| `"packed-host"` | Packed binary, host byte order (in-process / same-arch only) |
| `"vendor:…"`    | Vendor-registered custom encoding                       |

`"cbor"` is the default and recommended choice for any bag that
crosses a process boundary with no version coupling.  The
`"packed-*"` family is an opt-in fast path for cases where both
endpoints are pre-agreed on the descriptor's CDDL — see
`../design/08-fast-paths-and-encoding.md`.

### `bytes`

The encoded field value.  Always a byte string.

### `short-id`

OPTIONAL.  A transport-negotiated unsigned integer that identifies a
`(qname, version, encoding)` triple within a session.  When present
on the wire, the transport MAY omit `qname`, `version`, and
`encoding` from the field.  Bags MUST round-trip back to the form
above when introspected (e.g. when forwarded to a transport that
does not share the same negotiation).

## Field ordering and duplicates

Field order is preserved by transports and is significant for
applications that care.  Duplicate `qname`s within one bag are
permitted; the convention for single-valued lookups is "last wins".

## Hierarchy

Bags nest via the `"sub-bag"` encoding tag.  A field's `bytes`,
when its `encoding` is `"sub-bag"`, is itself a CBOR-encoded
`fss-bag`.  Receivers SHOULD recurse into sub-bags transparently
when introspecting or forwarding.

## Forwarding semantics (the key extensibility property)

A receiver that does not recognise a field's `qname` MUST be able to
pass the field unchanged to a downstream consumer.  This guarantees
that adding new fields anywhere in the federation never breaks
intermediate nodes.

This is the central reason the bag mechanism exists: any node, any
vendor, any time can add new descriptor packages and the rest of the
federation continues to function.

## Wire-efficiency

Naive CBOR encoding of a bag carries `qname` and `version` strings
on every field, every message.  This is acceptable for low-rate
exchanges but expensive for high-throughput buses.

Transports MAY apply two compression strategies:

1. **Short-ID negotiation.**  At session start, peers exchange a
   small bag mapping each `(qname, version, encoding)` triple they
   will use to a `uint`.  Subsequent bags use the `short-id` field
   in place of the strings.

2. **Schema-aware framing.**  When both ends are configured with
   the same descriptor packages, the transport MAY use a
   shorter-than-CBOR framing — e.g. a fixed binary layout matching
   the descriptor's CDDL.  This is OPTIONAL and transport-specific;
   the canonical CBOR-of-bag form remains the reference.

Both optimisations are transport choices and MUST NOT be visible at
the descriptor / bag level.
