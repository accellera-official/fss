# core:: — FSS-internal atoms

The `core::` namespace is reserved for atoms defined by the FSS
standard itself.  Currently it contains a single atom,
`core::Extensions`, which is the canonical mechanism for hops along
an FSS path to attach information to a carrier without changing its
protocol id.

## Catalogue

| Atom              | Version | wire          | byte_size                        | mutable_by | read_by | phase | Description                                                                                        |
|-------------------|---------|---------------|----------------------------------|------------|---------|-------|----------------------------------------------------------------------------------------------------|
| [`core::Extensions`](Extensions.libsonnet) | 1       | —             | none (sub-meta)                  | either     | both    | both  | Extension hook; a sub-meta describing further bytes in the one data region (carries no data bytes of its own; excluded from the id hash). |

## Semantics

`core::Extensions` uses the `sub-meta` layout: a nested meta whose
entries describe further bytes in the carrier's single data region;
it has no data bytes of its own.  A hop grows the data region, writes
its bytes, and adds a sub-meta describing them; the sub-meta typically
nests the existing extension chain (a further `core::Extensions`
pointing at what came from upstream).

Dispatch is on the outer carrier's protocol id, which is computed
from the core atoms only.  `core::Extensions` content does not affect
the id.  See
[docs/spec/04-protocols.md](../../../docs/spec/04-protocols.md)
§Extensions for the full recursive-wrapping semantics and sealed
protocol rules.

## Future atoms

Other FSS-internal atoms (e.g., lifecycle markers, standard error
payload) will be added to this namespace when the spec defines them.
