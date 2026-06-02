# FSS Specification — Conformance

What a transport binding must demonstrate to call itself FSS-conformant.

## Conformance levels

There are two:

1. **Bag conformance.**  The binding can serialise and deserialise
   any valid `fss-bag` per `02-bag-mechanism.md` and survive the
   conformance corpus's round-trip vectors.
2. **Forwarding conformance.**  The binding correctly passes through
   fields with unknown `qname` or `version` without dropping or
   corrupting them.

A claim of "FSS-conformant" without qualification means both.

Conformance against any specific descriptor package (e.g.
`fss-community:basics`, `fss-community:tlm-fields`) is a separate
claim, made independently by each binding and each package.

## Conformance corpus

The standard ships a corpus of CBOR test vectors at
`../conformance/vectors/` (to be populated).  Each vector is a triple:

- An input bag, in CBOR.
- A description of what the receiver should observe (which fields,
  with what decoded values).
- An expected output bag, in CBOR (for round-trip tests).

A conformant binding processes every vector and produces the expected
observations and outputs.

## What conformance does NOT require

- Support for any particular descriptor package.
- Support for any particular wire optimisation (short-IDs,
  schema-aware framing).
- Performance characteristics.
- Real-time guarantees.
- Authentication / authorisation.

These are out of the standard's scope; bindings document their own
guarantees.

## Self-certification

For now, conformance is self-certified: a binding's authors run the
corpus and publish results.  The FSS community may later establish a
neutral test lab; this is governance work outside the spec's scope.

## Versioning of the conformance corpus

The corpus is versioned independently from the spec, on the same
semver scheme.  A binding declares which corpus version it has
passed; a peer can use this to decide whether to trust the
declaration.
