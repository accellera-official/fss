# FSS Specification — Introduction

**Status:** Draft 0.1
**Date:** 2026-05-14

## What FSS is

The **Federated Simulation Standard (FSS)** is a minimal, transport-neutral
protocol for any simulator to exchange any kind of message with any
other simulator.

FSS standardises **two things** and only two things:

1. **A bag mechanism** — a self-describing, dynamically-extensible
   message shape.  See `02-bag-mechanism.md`.
2. **A descriptor mechanism** — a way to describe the contents that may
   appear in a bag, by qualified name and version.  See
   `03-descriptor-mechanism.md`.

The standard allocates **no** descriptors itself.  Every descriptor —
including identity, time, status, lifecycle, transactions, and every
domain interface — lives in a user-published CDDL package outside the
standard.  See `04-conventions.md` for non-normative conventions and
the `interface-examples/` directory for community packages that other
deployments may reuse.

## What FSS is not

FSS does **not** standardise:

- Any specific transport (Zenoh, FMI, sockets, in-process plugins, …
  are all valid carriers).
- Any specific RPC or pub/sub semantics — these are transport choices.
- Any specific domain interface — TLM bus, CAN, AXI, network packets,
  control surfaces are all USER-published descriptor packages, never
  part of the standard.
- Any specific implementation language.
- Any specific package format for shipping nodes.

The standard's scope is intentionally small: one shape, one descriptor
mechanism, a handful of conventions.  Everything else is a binding,
a domain package, or an implementation detail.

## Design principles

1. **Schema-first, code is generated.**  CDDL descriptors are the
   source of truth.  Language bindings, wire encoders, transport glue
   are all emitted by tooling.
2. **Anyone can extend a bag at any time.**  No central authority gates
   what fields a bag may carry.  Receivers ignore unknown fields and
   forward them unchanged.
3. **No privileged transport.**  Every transport is a binding.  Zenoh,
   FMI 3.0, in-process plugins, shared memory, sockets are all peer-equal.
4. **No privileged language.**  Every conformant transport binding
   provides a canonical C ABI as the FFI floor.  Native bindings in
   other languages are encouraged but optional.
5. **Versioning all the way down.**  Every field carries the version
   of the descriptor's package.  Schema evolution is a per-package
   concern with documented rules.
6. **CBOR + CDDL.**  The wire encoding is normatively CBOR; the schema
   language is normatively CDDL.  Transports that prefer other encodings
   adapt at their boundary (see `../design/06-non-cbor-transports.md`).
7. **No reserved descriptors.**  v0.1 of the standard allocates
   nothing in the `fss:` namespace.  Future versions may reserve and
   allocate package names via a clear governance process; until then,
   every descriptor — including those that look "obviously universal"
   — lives in user-published packages.

## Reading order

For implementers:

1. `02-bag-mechanism.md` — the wire shape
2. `03-descriptor-mechanism.md` — the schema language and qname rules
3. `06-versioning.md` — schema evolution and compatibility
4. `05-conformance.md` — what a transport binding must demonstrate

For reviewers:

1. `01-introduction.md` (this file)
2. `04-conventions.md` — well-known qnames, lifecycle / discovery patterns
3. The CDDL files in `../cddl/`
