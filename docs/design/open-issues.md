# Open issues

Honest list of what the current design does not yet settle.  Scoped to
the carrier / atom / CDDL-profile / sub-meta model in `docs/spec/`.
Resolved or superseded issues are not kept here.

## 1. Hash function

`id` is a 64-bit hash of the canonical CBOR meta.  **FNV-1a-64** is the
working candidate (`docs/spec/01-carrier.md` §Identity).  It is fast and
trivial to implement in any language, but is not collision-resistant.
Open: keep FNV-1a-64, or pick a stronger 64-bit function before freeze?
The id is content-addressing, not security — collisions degrade dispatch,
they don't breach trust — so FNV-1a-64 is probably adequate.  Decide and
fix it; every conforming implementation must agree.

## 2. Carrier-id validation in dispatch — RESOLVED

The spec now mandates identify-or-reject as a conformance point
(docs/spec/06-conformance.md requirement 7 and
docs/spec/05-abi-conventions.md §Consuming a carrier's fields).
A receiver MUST either recognise the carrier's `id` (Path A: use the
known layout directly) or resolve the needed fields by qname from the
meta (Path B).  It MUST reject any carrier it can neither recognise
nor resolve — no reinterpreting unknown bytes at guessed offsets.

Reference implementation: `languages/systemc-tlm/include/fss/systemc_tlm/artefact.h`
(Path A: `FSS_TLM_ID` fast path; Path B: `fss_meta_resolve` for foreign
carriers; reject on absent/incomplete meta).  Exercised by
`fss_sc_spi_memory_load` (Path A + Path B + reject path).

## 3. Sub-meta over the wire

In-process, an extension grows the one data region (realloc) and adds a
sub-meta whose entries point into it (`docs/spec/04-protocols.md`
§Extensions).  Across a process boundary the whole thing must serialise:
the grown data region plus the nested sub-meta chain, reconstructed at
the receiver.  The in-process meta is already CBOR, so the meta side is
solved; the open part is the framing that carries data-region + meta
together on a wire transport, paid once per cross-process hop.  Needs a
concrete wire format.

## 4. `fss:local-ptr` inlining mechanics

A wire transport MUST inline a `fss:local-ptr` field's pointed-to bytes,
drop the layout, and set `byte_size` to the inlined length
(`docs/spec/02-encodings.md`).  The length comes from the companion atom
named by `attrs.length_at`.  Open: pin down the inlining algorithm
(ordering when several pointer fields share a length atom; what happens
to the now-unused length field) so two transports inline identically and
produce the same wire-form id.

## 5. CDDL profile boundaries

The flat-layout profile is deliberately small: fixed-width scalars,
`bstr`, `tstr`, plus the FSS `layout` constructs.  No flags/bitfields
(`.bits`), no in-line arrays or nested records.  Open: which, if any, of
these are worth adding?  Each addition is a new byte-mapping rule FSS
must define (CDDL types alone don't fix layout) and every implementation
must support.  Default answer: stay minimal; add only on a real need.

## 6. Sub-meta recursion depth

A sub-meta can nest sub-metas without bound; a malformed carrier could
recurse arbitrarily.  Receivers need a depth limit.  Open: spec-mandated
default (e.g. 16) or per-binding?

## 7. Simulation-lifecycle protocol

`core_protocols/sim-events/` is a single-carrier skeleton (one phase-transition
or time-advance per round-trip).  The real protocol — phase choreography
(Bound→Elaborated→…→Stopped), time-grant negotiation, asynchronous
responses, a mid-elaboration host-binding window — is unspecified.
The bind/lifecycle design is settled at the single-carrier level
(see `docs/design/binding-and-phases.md`); multi-message choreography
is the remaining open block.  Ties into needing a psystemc
mid-elaboration pause.

## 8. Endpoint naming and discovery

The `name` passed to `transport->open` is transport-defined and
undocumented (`docs/spec/05-abi-conventions.md`).  Bind today is one-way
(initiator holds the target's endpoint, not vice versa), which suffices
for request/response but not for peer-initiated async (callbacks,
interrupts).  Broader discovery — peer-to-peer federations, late joiners,
no central orchestrator — is unaddressed.  All v0.2; bind direction and
discovery should be designed together.

## 9. Typed `config::ParamValue`

`config::ParamValue` is opaque `bstr` in v0.1.  Typed value-shapes
(integer / float / string / boolean) are deferred; the intent is to
describe them with a sub-meta, not a separate carrier.  Depends on the
config protocol's broader design.

## 10. Codegen — deferred, not planned

A code generator for typed *accessors* (Jsonnet/CDDL → C/Rust/Python get/set)
was prototyped (`gen-typed-c`, since removed; recoverable from git history)
but is not part of the design.  Reasoning: transports never read fields;
federated models already have native structures; a new-model author writing
against a known carrier hand-writes a handful of offset accessors more cheaply
than adopting a codegen toolchain.

We DO generate the **drift-prone constants** — `fss_compile.py --emit-c-header`
emits a carrier's `FSS_<X>_ID` + canonical `FSS_<X>_META[]` (build-time, e.g.
`fss/known_carriers/tlm_id.h`, `fss/core_protocols/sim.h`).  Those can't be hand-
maintained sensibly and must track the composition exactly; the hand-written
*accessors* (offsets) stay hand-written.  Offset drift is guarded by
the `c_meta_resolver` test (Path B resolved from the generated meta must equal
the hand-written Path-A offsets).

The generic, protocol-independent **meta resolver** (`qname → offset`, cached
by `(id, qname)`) EXISTS at `languages/systemc-tlm/include/fss/c/meta.h` +
`languages/systemc-tlm/meta.c`; its first consumer is the SystemC receiver's Path B.
Rust/Python get their own when a consumer in those languages needs Path B.

Revisit accessor codegen only if many-protocols × many-languages makes hand-
written accessors a real maintenance cost.

## 11. Authentication / authorisation / trust

Not addressed.  Each transport handles its own.  The spec should probably
require every binding to document its trust model.  Out of scope for the
mechanism; critical for any real deployment.

## 12. Governance

Which body stewards the standard (Modelica Association, Eclipse, an
independent project)?  Out of scope for the spec text, but blocks any
real release.
