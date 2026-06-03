# atoms/

Canonical atom registry for FSS.  Each subdirectory is a namespace;
each namespace's `README.md` is the human-readable catalogue of atoms
in that namespace; each `<namespace>.libsonnet` barrel file is the
machine-readable mirror that imports all per-atom files in the namespace.

This registry is shared by both `core_protocols/` (FSS-owned protocols) and
`known_carriers/` (externally-defined protocol carriers).

## Layering

Atoms sit between the **flat-layout profile** (mechanical byte interpretation,
defined in [docs/spec/02-encodings.md](../docs/spec/02-encodings.md))
and **carrier shapes** (compositions of atoms with magic ids and
behaviour, defined in `core_protocols/` and `known_carriers/`).

The atom mechanism is normatively specified in
[docs/spec/03-atoms.md](../docs/spec/03-atoms.md).

## Namespaces

| Namespace  | Purpose                                                       |
|------------|---------------------------------------------------------------|
| `fss::`    | FSS-internal atoms (Extensions, lifecycle markers).           |
| `txn::`    | Transactional interaction: locator + operation + payload + result (TLM read/write is one instantiation). |
| `config::` | Configuration parameter exchange (generic; SystemC-CCI is one binding mapping). |
| `sim::`    | Simulation lifecycle and time-advance.                        |

Anticipated future namespaces (added when concrete consumers appear):
`debug::`, `routing::`, `tlm-events::`.

## Adding an atom

1. Pick a namespace; create a new one if no existing namespace fits.
   Reserve `core::` for FSS format primitives.  (Prefer reusing a shared
   `txn::` role over minting a near-duplicate atom; a field that is genuinely
   protocol-specific and not reusable vocabulary is defined *inline* in its
   carrier composition, not here — cf. `tlm::GpOption`, `can::Ide`.)
2. Choose the qname, `wire` type, and version (start at `1`).  A shared role
   atom uses a width-agnostic `wire` (`uint`/`int`) and takes its width from
   each carrier's `byte_size`.
3. Create `atoms/<namespace>/<LeafName>.libsonnet` with the
   atom object literal (fields: `qname`, `version`, `wire`,
   `description`, optional `default_encoding` (the meaning→wire-value map for
   an enum; a composition MAY override it per carrier), `mutable_by`,
   `read_by`, `phase`).
4. Add an entry to the namespace barrel `atoms/<namespace>.libsonnet`:
   `LeafName: import '<namespace>/<LeafName>.libsonnet',`.
5. Add the human-readable entry to the namespace's `README.md`.

The barrel and the README MUST agree on every atom's qname, version,
and the `wire` CDDL type (which fixes the byte width for fixed-size types).
