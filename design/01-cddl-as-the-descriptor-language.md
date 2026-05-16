# CDDL as the descriptor language

This document explains why CDDL was chosen and how FSS uses it.
For the normative spec see `../spec/03-descriptor-mechanism.md`.

## Why CDDL

The FSS data layer is "everything is a CBOR bag of self-describing
fields."  We need a schema language that:

- Describes CBOR shapes precisely.
- Has no opinions about RPC, services, interfaces, or transports.
- Is small and learnable.
- Has IETF or similar long-term governance.
- Has multi-language codegen tooling.

[CDDL — RFC 8610](https://www.rfc-editor.org/rfc/rfc8610), with
extensions in [RFC 9165](https://www.rfc-editor.org/rfc/rfc9165),
hits all five.  Alternatives considered and rejected:

| Tool                | Why not                                              |
|---------------------|------------------------------------------------------|
| WIT (Wasm CM)       | Built around interfaces and worlds; everything we'd use is record/variant; tooling is wasm-leaning. |
| protobuf 3          | Imposes its own wire format (incompatible with CBOR); RPC baggage. |
| FlatBuffers         | Same — own wire format, own RPC framework. |
| Cap'n Proto         | Same. |
| JSON Schema         | Verbose; describes JSON, not CBOR. |
| Avro                | JSON-described; Hadoop-ecosystem-flavoured. |
| ASN.1               | Mature, but heavyweight tooling and learning curve. |
| Custom mini-IDL     | All the work, none of the ecosystem. |

CDDL pairs naturally with CBOR — they were co-designed in the IETF
CoRE WG.  Picking CDDL almost forces picking CBOR (and we did).

## What CDDL gives us out of the box

- Records (`= { field: type, ... }`)
- Variants and enums (`= "a" / "b" / "c"`)
- Lists and maps (`= [* type]`, `= { * key => value }`)
- Optionals (`? field`)
- Numeric size constraints (`uint .size 8`)
- Recursive types
- Type aliases and parameterisation
- Comments (which we hoist into generated docstrings)

All of which we need; none of which is RPC- or transport-specific.

## What FSS adds on top

CDDL alone doesn't tell you how a descriptor is identified globally,
what version it is, or how packages relate.  FSS adds those as
conventions:

- Each CDDL file declares its package name and version in a comment
  header.
- Each top-level type definition becomes a descriptor; its qname is
  `<package-name>/<type-name>`.
- The package's namespace prefix (`fss:`, `fss-community:`,
  vendor-specific) is part of the package name.

These are the only FSS-specific rules.  No CDDL grammar extension is
required.

## Annotations

CDDL has comments but no rich annotation system.  FSS uses
docstring conventions parsed by codegen:

```cddl
; Bus address.  qname: "fss-community:tlm-fields/address"
;
; Identifies a memory-mapped address space and an offset.
; @unit: byte
; @since: 0.1.0
fss-community-tlm-fields-address = {
    space:  tstr,
    offset: uint .size 8,
}
```

Lines beginning `;` are CDDL comments.  Codegen parses `@key value`
directives out of them.  Recognised directives (so far):

| Directive        | Meaning                                     |
|------------------|---------------------------------------------|
| `@unit: <unit>`  | Physical unit for numeric fields.           |
| `@since: <ver>`  | Package version this field was introduced.  |
| `@deprecated`    | Field is deprecated; tooling should warn.   |
| `@encoding: <e>` | Override default encoding tag.              |

This is convention-on-comments, not a CDDL grammar extension.

## Practical limits

- CDDL doesn't natively express "this is a sub-bag" — we use the
  encoding tag in `fss-bag-field` to signal that.
- CDDL recursion through records works but is awkward; for nested
  bags we encode the inner bag as a `bstr` field whose interpretation
  is "another fss-bag".  Cleaner than mutual recursion through CDDL
  type definitions.
- CDDL has no first-class versioning; we layer the package-version
  convention on top.
- CDDL tooling for typed-codegen in C/Rust is less mature than
  protobuf's.  Expect to write ~500 LOC of tooling per language to
  reach feature parity.

## Worked example

A bag-field carrying a TLM address:

CDDL descriptor (in `fss-tlm-fields.cddl`):
```cddl
fss-community-tlm-fields-address = {
    space:  tstr,
    offset: uint .size 8,
}
```

The wire encoding inside an `fss-bag-field`:
```
qname    = "fss-community:tlm-fields/address"
version  = "0.1.0"
encoding = "cbor"
bytes    = CBOR( {"space": "system", "offset": 0x1000} )
```

The `bytes` decoding follows the descriptor's CDDL exactly.  No
WIT-style canonical-ABI flattening is needed — CBOR is the canonical
wire form.
