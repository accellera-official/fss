# FSS Specification

FSS — Federated Simulation Standard — defines a minimal mechanism for
inter-simulator communication: a carrier (the data envelope), a
flat-layout profile over CDDL for typing fields, an atom registry
mechanism for naming reusable semantic field shapes, and conventions
for composing atoms into protocols.  This document set is the
normative spec.

The data layer has two halves.  **Logical** — atoms (`atoms/`, see
[03-atoms.md](03-atoms.md)) name reusable semantic *roles* (a locator,
an operation) independent of bytes.  **Physical** — carrier
compositions (`known_carriers/`, `core_protocols/`, see
[04-protocols.md](04-protocols.md)) pin those roles to concrete byte
offsets, widths, and enum encodings.  One logical role can appear in
many physical layouts, which is what lets different protocols share a
vocabulary and be bridged.

## FSS in two minutes

A **carrier** is the only thing FSS standardises: a small header
(`fss_carrier_t`) wrapping a flat data region plus a CBOR **meta** that
describes that region's fields.  The carrier's `id` is a hash of the
meta — both ends build the same meta independently and get the same id,
so dispatch is one integer compare with no shared registry.

An **endpoint** is a named carrier sink/source owned by an **artefact**
(a loadable simulation component).  A **transport** — in-process, shared
memory, or zenoh — resolves endpoints by name and `bind`s them,
installing a direct `send` callback, after which the transport is off
the hot path.  An **orchestrator** loads the artefacts as **nodes**,
binds them into a topology, and drives lifecycle and configuration as
ordinary carriers over the reserved `fss/` control ports.

That is the whole mechanism: typed data envelopes flowing between named
endpoints over interchangeable transports.  Everything else — atoms,
protocols, bindings — is how carriers are *described and composed*, not
new machinery.

## Sections

| File                                           | Subject                                                              |
|------------------------------------------------|----------------------------------------------------------------------|
| [00-object-model.md](00-object-model.md)       | Object kinds: carrier, endpoint, transport, artefact, model, binding. |
| [01-carrier.md](01-carrier.md)                 | Carrier struct, meta format, id computation.                         |
| [02-encodings.md](02-encodings.md)             | Field types: the CDDL flat-layout profile.                           |
| [03-atoms.md](03-atoms.md)                     | Formal atom structure and naming convention.                         |
| [04-protocols.md](04-protocols.md)             | Atom composition, magic ids, behavioural specification.              |
| [05-abi-conventions.md](05-abi-conventions.md) | Reference shapes for the transport ABI and artefact ABI (informative). |
| [06-conformance.md](06-conformance.md)         | What conforming implementations must do.                             |

## Reading order

00 introduces the object kinds.  01 → 02 → 03 → 04 establishes the
data layer end-to-end.  05 and 06 are about implementation conventions
and conformance.  Each section is self-contained; there are no forward
dependencies on later docs.

## Status

Working draft.  Specific values noted as **WORKING CANDIDATE** (e.g.
the hash function `FNV-1a-64`) are subject to change before the
standard is finalised.
