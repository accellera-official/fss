# FSS — Federated Simulation Standard

**Status:** Initial proposal (v3 — bag-everything model)
**Date:** 2026-05-14
**Author:** Mark Burton (research compiled with Claude assistance)

---

## 0. Executive summary

FSS is a deliberately tiny standard for federated simulation.  It
defines two things and only two things:

1. A **bag** — a self-describing, dynamically-extensible message
   shape; an ordered list of fields, each carrying a qname + version
   + encoding + bytes.
2. A **descriptor mechanism** — a way to describe what may go in a
   bag, written in CDDL (RFC 8610), encoded in CBOR (RFC 8949), and
   identified globally by qualified name.

That's the whole standard.  No descriptors are allocated by it —
not identity, not time, not status, not lifecycle, nothing.  All
descriptors live in user-published CDDL packages outside the
standard.

Everything else — TLM bus semantics, CAN, AXI, lifecycle, discovery,
configuration, control, identity, time, status, vendor extensions —
is community-published descriptor packages.  Transports (Zenoh,
FMI 3.0, in-process plugin, shared memory, …) are peer-equal
bindings outside the standard.

Reference content for the proposal lives in `~/work/fss/`:

- The normative CDDL files in `cddl/`.
- The spec prose in `spec/`.
- Example community packages in `interfaces/`.
- Architectural notes in `design/`.
- A worked TLM-over-Zenoh sketch in `examples/tlm-pingpong/`.

This report explains how we got here, what was considered, and what
remains open.

## 1. The mandate

Three architectural commitments emerged from working through the
qbox `fss_*` design:

1. **Schema-first, code is generated.**  Descriptors are the source
   of truth.  Codegen emits typed bindings per language and per
   transport.
2. **No privileged transport.**  Zenoh, FMI 3.0, in-process plugin,
   shared memory, sockets are peer-equal bindings.  The standard
   does not pick a winner.
3. **Dynamic extensibility is first-class.**  Anyone can add a new
   field to any bag at any time without coordinating with anyone.
   Receivers ignore unknown fields and forward them unchanged.

The third commitment is what shifted the design from a typed-record
schema (the WIT iteration in `prior-design/`) to the bag mechanism.
Static records can't model "anyone, any time, any new field" without
becoming a typed-record-with-an-escape-hatch, which is the worst of
both worlds.

## 2. What exists already (the qbox sketch)

`/Users/mburton/work/qbox/systemc-components/common/include/fss_interfaces.h`
defines six C-ABI interfaces with vtables of function pointers:
`fssBindIf`, `fssBusIf`, `fssConfigIf`, `fssEventsIf`, `fssTimeSyncIf`,
`fssControlIf`.  Plus `fssCreateNode()` / `fssDestroyNode()` as the
dynamic-load entry.

The strengths the qbox sketch had that we want to keep:

- Pure C, dlopen-friendly.
- Symmetric bind: each peer gets a handle to the other's interfaces.
- Genuinely dynamic at the bus level: `addItem(name, size)` lets any
  side add new named items at runtime; `getIndex(name)` is the
  lookup.
- A small core: six interfaces, well under 200 lines of C.

The weaknesses we want to fix:

- The "bus" was generic-by-API but domain-specific by convention —
  test code encoded a TLM contract via item indices 0/1/2/3.
- No machine-readable schema for what a node provides.
- Versioning was a per-struct `uint64` with no formal compatibility
  rules.
- `doCommand(json-string)` was a stringly-typed escape hatch.
- No discovery story beyond "shared library export name".
- No multi-language story beyond manual C bindings.

The bag-mechanism design retains the dynamic property and adds a
machine-readable schema language, version-per-field discipline, and
transport pluggability.

## 3. Prior art surveyed

### 3.1 Schema languages

| Tool                | Status in this design                                            |
|---------------------|------------------------------------------------------------------|
| **CDDL**            | **Chosen.**  CBOR-native, no RPC baggage, IETF-governed, small.  |
| WIT (Wasm CM)       | Considered (see `prior-design/wit-attempt/`); rejected once we went bag-everything because WIT's interface/world machinery was unused. |
| protobuf 3          | Imposes its own wire format; conflicts with CBOR mandate.        |
| FlatBuffers         | Same.                                                            |
| Cap'n Proto         | Same; over-specifies RPC.                                        |
| JSON Schema         | Verbose; describes JSON, not CBOR.                               |
| Avro                | JSON-based; Hadoop-flavoured; not the right ergonomic.           |
| ASN.1               | Mature but heavyweight; not pulling its weight.                  |

CDDL pairs naturally with CBOR — they were co-designed in the IETF
CoRE WG.  This near-forces picking CBOR as the wire format, which
we did.  See `design/01-cddl-as-the-descriptor-language.md`.

### 3.2 Transports

| Transport             | Status                                                       |
|-----------------------|--------------------------------------------------------------|
| **Zenoh**             | **PoC target.**  Eclipse, multi-language, multi-scale.       |
| In-process plugin     | qbox-style; trivially cheap; no serialisation needed.        |
| FMI 3.0               | Carries CBOR bag in a `Binary` variable; modelDescription.xml for discovery. |
| DCP                   | Right binding for real-time / cross-host / HIL.              |
| Apache Arrow C Data IF| Right escape hatch for high-bandwidth structured payloads.   |
| ROS 2 / DDS           | Either tunnel CBOR through a `byte[]` message or codegen per descriptor. |
| HLA / IEEE 1516       | Out of scope; heavyweight; defence-flavoured.                |

All are peer-equal bindings.  The standard does not privilege any.
See `design/02-zenoh-binding.md` and `design/06-non-cbor-transports.md`.

### 3.3 Adjacent influences

- **FMI 3.0** — much of the time/clock/lifecycle vocabulary in
  `fss-community:basics` is borrowed from FMI 3.0.  The Layered Standards model
  (extra/<name>/) influenced our "community packages outside the
  standard" approach.
- **SSP** — the obvious answer for "deploy a federated system as one
  artefact" if FSS later wants packaging.
- **gRPC + protobuf** — the model for "schema is canonical, codegen
  emits everything".  We use the model, not the tool.
- **Cap'n Proto** — taught us that zero-copy + dynamic capability
  introspection is achievable.  Its RPC machinery is over-specified
  for our needs but its principles are good.

## 4. The shape of the standard

```
fss-standard/
├── cddl/
│   └── fss-bag.cddl                ★ the bag mechanism (~100 lines, only normative CDDL)
├── spec/
│   ├── 01-introduction.md
│   ├── 02-bag-mechanism.md
│   ├── 03-descriptor-mechanism.md
│   ├── 04-conventions.md
│   ├── 05-conformance.md
│   └── 06-versioning.md
└── conformance/
    └── vectors/                    CBOR round-trip + forwarding tests
```

Total normative content: two CDDL files, six markdown documents,
plus a CBOR test corpus.  Roughly 1k lines of prose plus a small
binary corpus.  That's the entire FSS standard.

Everything that moves fast — interface libraries, codegen, transport
runtimes — lives outside the standard.  See
`design/04-fss-repo-vs-impl.md`.

## 5. What's NOT in the standard

To be explicit:

- Any specific transport (Zenoh, FMI, …).
- Any specific RPC / pub-sub semantics — these are transport choices.
- Any specific domain interface (TLM, CAN, AXI, …).
- Any specific implementation language.
- Any specific package format.
- Any specific real-time / determinism profile.

These either live in community packages, in transport bindings, or
in user implementations.  Not in the standard.

## 6. Open questions

Documented in detail in `design/05-open-issues.md`.  The headline ones:

1. **CBOR-as-the-mandate.**  We bet this is the right encoding to
   normatively pick.  Adapters exist for transports that prefer
   something else; if the adapter cost ever exceeds the benefit, we
   relax the mandate in v1.0.
2. **CDDL tooling maturity.**  Less polished than protobuf;
   ~3k LOC of codegen + per-language runtime work is needed.
3. **Performance of typed accessors.**  Linear scan on every lookup;
   runtime libraries hash-cache for hot paths.
4. **Forwarding semantics under short-ID compression.**  If a
   transport applied short-IDs, what does "pass through unchanged"
   mean?  Per-binding answer.
5. **Determinism.**  CBOR is not canonical by default.  Probably
   mandate the "deterministic encoding" subset (RFC 8949 §4.2) for
   reproducibility-sensitive contexts.
6. **Dynamic descriptor discovery.**  v0.1 assumes both ends know
   the descriptor by qname and version; v0.2 might let nodes
   fetch CDDL on demand from a registry.
7. **Authentication / authorisation.**  Transport concern; standard
   says little.
8. **Governance.**  Modelica Association, Eclipse Foundation,
   independent project — each has tradeoffs.  Out of scope for the
   spec text but blocks a real release.

## 7. The PoC plan

Explicitly outside the standard.  The PoC's job is to confirm the
shape of the design works in practice; no part of the PoC is
normative.

Constraints:

- **Transport: Zenoh.**  Multi-language, multi-scale, no schema
  imposed.
- **Languages for the demo: C and Rust.**
- **Two nodes.**  Initiator (`cpu0`) + target (`mem0`).
- **TLM bus example.**  Mirrors the qbox `fssBusIf` test.

Deliverables: a `tlm-pingpong/` example showing one CDDL package
producing typed bindings + Zenoh glue + manifest publication, with
both nodes built from the same descriptors.  Sketch is in
`examples/tlm-pingpong/`.

Acceptance: the same descriptor packages, regenerated against an
in-process-plugin transport, work without changes to the
hand-written code.  Demonstrating "same schema, two transports" is
the whole point.

## 8. Design history

This is the third iteration.

- **v1**: FMI 3.0 + Layered Standard.  Wrong because LS-BUS bakes in
  specific bus protocols at the standard level — the opposite of the
  goal.
- **v2**: WIT + Zenoh.  Cleaner — schema-first, transport-pluggable.
  But still typed records for transactions, with extension as a
  side-pocket.  Lost the qbox dynamic-extensibility property.
- **v3** (this report): bag-everything.  The interface mechanism IS
  the bag.  The standard provides the bag and a tiny well-known
  descriptor set; everything else is community packages.  The
  qbox dynamic property is restored as a first-class feature, not an
  afterthought.

The v1 and v2 working notes are preserved at
`prior-design/wit-attempt/` for reference.

## 9. Sources

**Normative pillars**
- [CDDL — RFC 8610](https://www.rfc-editor.org/rfc/rfc8610) +
  [extensions — RFC 9165](https://www.rfc-editor.org/rfc/rfc9165)
- [CBOR — RFC 8949](https://www.rfc-editor.org/rfc/rfc8949)

**Inspirational standards**
- [FMI 3.0](https://fmi-standard.org/docs/3.0/) ·
  [Layered Standards](https://fmi-standard.org/news/2024-04-30-Layered-Standards/) ·
  [FMI-LS-BUS](https://github.com/modelica/fmi-ls-bus)
- [SSP](https://ssp-standard.org/)
- [DCP](https://dcp-standard.org/)
- [Apache Arrow](https://arrow.apache.org/overview/)

**Schema-language alternatives evaluated**
- [WIT (Wasm Component Model)](https://github.com/WebAssembly/component-model/blob/main/design/mvp/WIT.md)
- [Protocol Buffers](https://protobuf.dev/) ·
  [Cap'n Proto](https://capnproto.org/) ·
  [FlatBuffers](https://flatbuffers.dev/)

**Transport candidates**
- [Eclipse Zenoh](https://zenoh.io/) ·
  [eclipse-zenoh/zenoh](https://github.com/eclipse-zenoh/zenoh)

**Local artefacts**
- `/Users/mburton/work/qbox/systemc-components/common/include/{fss_interfaces.h,fss_utils.h}`
- `/Users/mburton/work/qbox/tests/components/fss/`
- `/Users/mburton/work/raw_if/`
