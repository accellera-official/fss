# FSS Specification — The Descriptor Mechanism

A **descriptor** describes what a bag-field's `bytes` mean.  Descriptors
are written in CDDL, organised into versioned packages, and identified
globally by qualified name.

## CDDL as the descriptor language

FSS descriptors are written in [CDDL (RFC 8610)](https://www.rfc-editor.org/rfc/rfc8610),
with the extensions in [RFC 9165](https://www.rfc-editor.org/rfc/rfc9165).

CDDL was chosen because:

- It is purpose-built for describing CBOR shapes — the FSS wire format.
- It is small and focused: it describes data, not interfaces or RPC.
- It has IETF governance.
- It is recursive and hierarchical natively.
- Codegen tooling exists in C, Rust, Go, Python, Ruby.

## Descriptor packages

A package is a single CDDL file (or, by convention, a single directory
of related files) declaring a coherent set of descriptors.

A package has:

- A **name** of the form `<namespace>:<package-name>`.
  Examples: `fss-community:basics`, `fss-community:tlm-fields`,
  `com.acme:axi-extra`.  The `<namespace>` MUST be a non-empty
  identifier following reverse-DNS conventions
  (`com.acme`, `org.example`) or a chosen short name
  (`fss-community`, `myvendor`).  The `fss:` namespace is reserved
  by the standard for possible future allocation; v0.1 allocates
  nothing in it.
- A **version** in semver form (`MAJOR.MINOR.PATCH`).
- One or more **type definitions** in CDDL.

Each type definition becomes a descriptor.  A descriptor's qualified
name (`qname`) is `<package-name>/<type-name>`.

The CDDL filename SHOULD be `<package-name>.cddl` and SHOULD declare
its name and version in a comment header (FSS does not yet rely on a
CDDL-level package directive — IETF CDDL does not have one).

## Conformance: what a descriptor declaration must include

A descriptor declaration in CDDL is just a CDDL type definition.  It
MUST be a CDDL definition that can be encoded to CBOR.  It SHOULD
include a docstring-style comment describing the field's intent in
plain language (this comment is hoisted into generated bindings).

Example minimal declaration:

```cddl
; FSS package: fss:tlm-fields, version 0.1.0
;
; Bus address.  qname: "fss:tlm-fields/address"
; Identifies a memory-mapped address space and an offset within it.
fss-tlm-fields-address = {
    space:  tstr,                ; address space identifier ("" = default)
    offset: uint .size 8,        ; byte offset
}
```

The `qname` of this descriptor is `fss:tlm-fields/address`.

## Reserved namespace

The `fss:` namespace is reserved by the standard for possible future
allocation.  v0.1 allocates **no** package names — there is currently
no `fss:core`, no `fss:anything`.  Future versions of the standard
may allocate package names via a documented governance process.
Until then, external publishers MUST NOT publish under `fss:`.

Recommended community packages live OUTSIDE the `fss:` namespace.
A loose convention places them under `fss-community:*` or just
under publisher namespaces (`org.modelica:tlm-fields`,
`com.qualcomm:axi-extra`, …).  This is convention, not a normative
requirement.

Common foundational descriptors (identity, time, status, etc.) that
many deployments will want are published as a community package —
see `interface-examples/fss-basics.cddl` for an illustrative
implementation.

## Versioning rules per package

The package's version (e.g. `0.1.0`) appears in the `version` field of
every bag-field that uses one of its descriptors.  Schema evolution
within a package follows semver:

- **Patch bumps** (`0.1.0` → `0.1.1`): editorial changes only.
- **Minor bumps** (`0.1.0` → `0.2.0`): additive changes — new
  descriptors, new optional fields in existing descriptors.  Old
  receivers MUST be able to decode messages from new senders by
  ignoring unknown fields.
- **Major bumps** (`0.1.0` → `1.0.0`): breaking changes — renamed or
  removed types, type incompatibility.  Old and new receivers
  generally cannot interoperate without an adapter.

Cross-version compatibility within a major version is the package
maintainer's responsibility.

## Descriptor introspection

A node MAY publish, alongside its manifest, the set of descriptor
packages it understands and their versions.  A peer can use this to
decide whether direct interoperation is possible or whether an
adapter is needed.

The shape of this descriptor-introspection bag is documented in
`04-conventions.md` §descriptor-introspection.

## Encoding tags revisited

Most descriptors use the `"cbor"` encoding tag.  Some use `"raw"` —
e.g. a payload that's a verbatim memory blob.  The choice is a
descriptor-level decision.  When using `"raw"`, the descriptor's
CDDL prose MUST document the byte layout precisely.

A descriptor MAY declare that its content is itself a bag, by using
the `"sub-bag"` encoding.  The CDDL definition in that case is just
`fss-bag`, and the descriptor's prose explains what fields are
expected inside.
