# Open issues

Honest list of things this design does not yet answer.

## 1. CBOR-as-the-mandate

The standard says "wire format is CBOR".  Transports that don't natively
prefer CBOR (FMI binary variables, raw shared memory, ROS 2 message types)
have to adapt at their boundary.  See `06-non-cbor-transports.md` for the
concrete plan.  The bet is: pick one good encoding and let adapters do
the work.  If the bet turns out wrong, we widen the standard later.

## 2. CDDL tooling maturity

CDDL parsers exist in C, Rust, Go, Python, Ruby — but none are as
polished as protobuf's `protoc`.  Codegen of typed wrappers is roughly
in the state protobuf was in ~2010.  We will have to maintain
codegen tooling ourselves.  Cost: ~3k LOC of Rust + per-language
runtime libraries.  Tractable, but a real ongoing investment.

## 3. Forwarding semantics for unknown fields

We say receivers MUST pass unknown fields through unchanged.  But:
what does "unchanged" mean when a transport applied short-ID
compression on the way in?  The receiver never had the strings.  The
binding has to either keep the strings around (cost: memory) or
re-negotiate short-IDs with the downstream peer (cost: handshake).
Probably handle this at codegen time per binding, not in the spec.

## 4. Dynamic descriptor discovery

A node receives a bag with a `qname` it has never heard of.  It
forwards correctly.  But can it ALSO learn what the descriptor *is*
on the fly, so a generic dashboard / logger can pretty-print it?
Idea: descriptor packages publish themselves over a well-known
Zenoh key (or any transport).  Nodes lazily fetch CDDL on-demand.
Out of scope for v0.1; relevant for v0.2.

## 5. Authentication / authorisation

Not addressed.  Each transport handles its own.  The standard
should probably mandate that every binding documents its trust
model.  For PoC: ignore.  For production deployments: critical.

## 6. Determinism / reproducibility

A federated simulation is reproducible only if every node is
deterministic and the bag delivery order is deterministic.  CBOR
encoding is not canonical by default (map key order, float
representations).  We probably want to mandate the
"deterministic encoding" subset of CBOR (RFC 8949 §4.2) for any
bag where reproducibility matters.  Open whether the spec
mandates that always or only optionally.

## 7. Performance of typed accessors

`fss_bag_get_address(bag)` does a linear scan of the bag's fields
each call.  For high-rate access we want either:

- a hash-map index built lazily on first lookup, or
- pre-positioning (codegen knows expected fields at known
  positions).

Probably the runtime library handles this transparently.  Spec
silent on it.

## 8. Hierarchy depth limits

A `sub-bag` field whose `bytes` is itself a bag can recurse without
limit.  Receivers should impose a depth limit to defend against
malicious or buggy bags.  Convention: 16 levels?  Spec or per-binding?

## 9. Cancellation

A long-running RPC (a slow TLM transaction, a slow lifecycle
transition) — how does the caller cancel?  The standard has no
cancellation primitive.  Convention: every long-running bag carries
a `deadline` field; receivers honour it.  Or: per-transport
mechanism.  Need to pick one.

## 10. Streaming

Some interactions (a stream of trace events, a continuous time-update
flow) are conceptually streams of bags.  Each bag is independent in
the FSS model.  Bindings provide stream semantics by their normal
pub/sub or stream APIs.  Should the spec recommend a "sequence
number" descriptor for ordered streams?  Probably yes.

## 11. Conformance corpus content

We ship a corpus.  What's in it?  At minimum:

- Round-trip encode/decode of every well-known descriptor
- Round-trip of an unknown-qname field (forwarding test)
- A nested sub-bag test
- A version-mismatch test

How big is "complete enough"?  Open question for the editor team.

## 12. CDDL as the only mandated descriptor language

Could we accept descriptors authored in other tools (protobuf,
JSON Schema) by converting to CDDL on ingress?  Probably yes,
non-normatively.  Worth considering for adoption but not for v0.1.

## 13. Governance

Modelica Association?  Eclipse Foundation?  Independent project under
some neutral umbrella?  Each has implications for IP, contributor
agreements, and ecosystem alignment.  Out of scope for the spec
itself but blocks any real release.

## 14. Schema-backwards-compat tooling

We claim semver-style evolution rules.  We need a tool that, given
two versions of a CDDL package, mechanically reports breaking changes.
Doesn't exist yet for CDDL; would have to build.
