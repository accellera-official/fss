# 03 — Atoms

An **atom** is a named, versioned semantic field shape — a reusable
building block for protocols.  Atoms sit between the flat-layout
profile (mechanical byte interpretation, see [02-encodings.md](02-encodings.md))
and protocols (atom compositions, see [04-protocols.md](04-protocols.md)).

Atoms are normative: their canonical definitions live in the FSS
atom registry under [`atoms/`](../../atoms/),
one subdirectory per namespace.  Implementations MUST use qnames as
registered when constructing carrier metas.

## Atom definition

Atom definitions are authored as Jsonnet (`.libsonnet`).  Each
file evaluates to a single object whose fields match the
definition shape below.  Jsonnet is a JSON-superset configuration
language with imports and value references; running
`jsonnet <file>` resolves all imports and emits standard JSON
for downstream tooling (validators, code generators).

Each atom is registered as an instance of the following shape:

```jsonnet
{
  qname:           '<namespace>::<Name>',  // string
  version:         1,                       // integer; bumped on incompatible change
  wire:            '<CDDL fragment>',       // flat-layout profile; see 02-encodings.md
  description:     '<prose>',
  allowed_values:  { Name: 0, Other: 1 },   // optional, for enum atoms
  layout:          '<fss-layout>',          // optional; an FSS construct CDDL can't express
  mutable_by:      'initiator' | 'target' | 'either',
  read_by:         'initiator' | 'target' | 'both',
  phase:           'request' | 'response' | 'both',
}
```

Mutability, role, and phase are intrinsic properties of the atom — they
describe how the atom is **always** used.  Protocols using an atom inherit
these values; they are not specified per-protocol unless a protocol
genuinely needs to override (which is rare and indicates the atom may be
misused).

- `qname` is the atom's globally unique identifier.  Receivers
  consult the registry to interpret a meta entry's `qname` field.
- `version` is bumped when semantics change incompatibly.  Type
  (`wire`) changes and width changes are always incompatible.
- `wire` is the atom's type, authored as a CDDL fragment from the
  closed flat-layout profile in [02-encodings.md](02-encodings.md):
  `'uint .size 8'` (fixed 64-bit), `'bstr'` (variable bytes), `'tstr'`
  (UTF-8 string), and so on.  It is the single authored source of the
  field's type; the compiler derives byte width and wire-meta type
  from it.  FSS adds no parallel type vocabulary.
- `layout` is optional and names an FSS construct CDDL cannot express —
  `'sub-meta'`, `'fss:local-ptr'`, `'fss:local-ptr-nul'` (see
  [02-encodings.md](02-encodings.md)).  Most atoms omit it; the byte
  mapping then follows from `wire`.  `core::Extensions` sets
  `layout: 'sub-meta'` and has **no `wire`** — it carries a nested meta,
  not data-region bytes.  The pointer layouts are normally a per-protocol
  override, not an atom-intrinsic value.
- `allowed_values` constrains enum-shaped atoms: a Jsonnet object from
  symbolic name to encoded integer value.

- `mutable_by` / `read_by` / `phase` are intrinsic to the atom.  Most
  atoms have a fixed role (e.g., an address is always set by the initiator,
  a status is always written by the target).  Protocols inherit these
  values from the atom registration; they are not redeclared in the
  composition unless a protocol genuinely needs to override an intrinsic
  value (which is rare and indicates the atom may be misused).

## Naming

Qnames use the form `namespace::Name`:

- **`namespace`** is lowercase; multi-word names use hyphens
  (`tlm-events::`).  The namespace `core::` is reserved for atoms
  defined by the FSS standard itself.
- **`Name`** is CamelCase.  A width suffix is appended where width
  matters semantically (`Address64`, `Length32`); no suffix when
  width is implementation detail (`Command`, `Status`).
- The separator is `::` (C++/Rust namespace style).

Qname strings are the normative identifier in carrier metas.  Two
implementations communicating MUST produce byte-identical qnames in
the canonical CBOR meta or they will not compute the same protocol
id.

## Registry layout

Canonical definitions live under [`atoms/`](../../atoms/):

```
atoms/
├── README.md                — namespace catalogue
├── core.libsonnet           — namespace barrel (imports all atoms in core/)
├── core/
│   ├── README.md            — human-readable catalogue (links to per-atom files)
│   └── Extensions.libsonnet — one file per atom
├── txn.libsonnet
├── txn/
│   ├── README.md
│   ├── Address64.libsonnet
│   ├── Command.libsonnet
│   ├── Length32.libsonnet
│   ├── Data.libsonnet
│   ├── Status.libsonnet
│   ├── StreamingWidth.libsonnet
│   ├── ByteEnable.libsonnet
│   ├── ByteEnableLength.libsonnet
│   └── DmiAllowed.libsonnet
├── config.libsonnet
├── config/
│   └── ...
├── sim.libsonnet
└── sim/
    └── ...
```

Each namespace directory contains a markdown `README.md` (catalogue
with links to per-atom files for human readers) and **one `.libsonnet` file
per atom** (file name matches the atom's leaf name).  The namespace barrel
`<namespace>.libsonnet` at the `atoms/` level imports every
per-atom file in the namespace.

## Adding an atom

1. Pick a namespace (or create one).
2. Choose qname, `wire` type, version (start at 1).
3. Create `atoms/<namespace>/<LeafName>.libsonnet` containing
   the atom object literal with all required fields.
4. Add an entry to the namespace barrel
   `atoms/<namespace>.libsonnet`:
   `LeafName: import '<namespace>/<LeafName>.libsonnet',`.
5. Add a row to the namespace's `README.md` catalogue with a link to
   the new file.

## Versioning

Atom versions are independent across atoms.  Protocol compositions
pin specific atom versions; bumping an atom's version creates new
protocol ids for every composition that uses it.  This is how
incompatibility is signalled: a receiver expecting version N of an
atom will not match a sender producing version N+1.
