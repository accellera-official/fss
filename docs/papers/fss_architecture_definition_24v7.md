# Federated Simulation Standard Architecture Definition Document

### A Standardized Data Model for Distributed, Multi-Node Simulation

**Version 24.7 — Draft**
**Date:** June 2026

Author: Martin Barnasconi

(c) 2026 Accellera Systems Initiative

---

## Table of contents

[Introduction](#introduction)

**[Part A — Standardized architecture & API](#part-a--standardized-architecture--api)**

1. [Motivation & problem statement](#1-motivation--problem-statement)
2. [Standardization concepts](#2-standardization-concepts)
3. [Topology policy](#3-topology-policy)
4. [Capability policy](#4-capability-policy)
5. [Assignment policy](#5-assignment-policy)
6. [Time advancement policy](#6-time-advancement-policy)
7. [Edge transaction policy](#7-edge-transaction-policy)
8. [Phasing policy](#8-phasing-policy)
9. [Control policy](#9-control-policy)
10. [Telemetry policy](#10-telemetry-policy)
11. [Open issues / Discussion topics](#11-open-issues--discussion-topics)

**[Part B — Reference implementation](#part-b--reference-implementation)**

12. [Implementation choices overview](#12-implementation-choices-overview)
13. [Topology deployment & build](#13-topology-deployment--build)
14. [Transport and configuration](#14-transport-and-configuration)
15. [Time synchronization and advancement](#15-time-synchronization-and-advancement)
16. [Phasing](#16-phasing)
17. [Adapter implementation](#17-adapter-implementation)
18. [Telemetry](#18-telemetry)
19. [Implementation roadmap](#19-implementation-roadmap)
20. [Open issues / Discussion topics](#20-open-issues--discussion-topics-1)

**Appendices**

[Appendix A — Standardized schema catalog](#appendix-a--standardized-schema-catalog)
[Appendix B — Key-expression reference (non-normative)](#appendix-b--key-expression-reference-non-normative)
[Appendix C — Glossary of terms and terminology](#appendix-c--glossary-of-terms-and-terminology)
[Appendix D — References to other standards and technologies](#appendix-d--references-to-other-standards-and-technologies)

---

## Introduction

This document proposes a standardized data model for distributed, multi-node simulation, intended as a candidate contribution to the **Federated Simulation Standard** — an initiative to define a standardized API for exchanging topology, capability, assignment, edge transaction, and telemetry information. With such standardized API in place, connecting two or more independent simulation nodes becomes a matter of implementing the same known contract, rather than writing custom integration code specifically for each simulation node.

The document is split into two parts that are intentionally kept apart:

- **Part A** describes *what can be* exchanged: the policies, their schemas, field semantics, and the architectural principles — such as the separation of intent, decision, and telemetry — that any conformant implementation is expected to uphold.
- **Part B** describes *how* one validating implementation binds Part A's schemas onto a concrete set of technology choices, used to confirm the schemas are sufficient and practical, not to define the standard itself.

Part A proposes the foundation of the **Federated Simulation Standard**, whereas Part B proposes a possible reference implementation, with the aim to validate the standard as described in Part A. Table 1 gives an overview of the elements to be standardized, and the implementation-defined elements.

*Table 1. Which elements of this document are proposed for standardization versus implementation-specific concepts*

| Elements | Scope | Specified in |
|---|---|---|
| Topology policy | To be standardized | Part A, chapter 3 |
| Capability policy | To be standardized | Part A, chapter 4 |
| Assignment policy | To be standardized | Part A, chapter 5 |
| Time advancement policy | To be standardized | Part A, chapter 6 |
| Edge transaction policy | To be standardized | Part A, chapter 7 |
| Phase policy | To be standardized | Part A, chapter 8 |
| Control policy | To be standardized | Part A, chapter 9 |
| Telemetry policy | To be standardized | Part A, chapter 10 |
| Topology deployment and build | Left to implementation | Part B, chapter 13 |
| Transport and wire encoding | Left to implementation | Part B, chapter 13–13 |
| Simulation engine binding | Left to implementation | Part B, chapter 15–16 |

---

# Part A — Standardized architecture & API

*Everything in this part describes what can be exchanged between an authoring simulation view and one or more simulation nodes — policies, field semantics, and the architectural principles a conformant implementation is expected to uphold. No transport, simulation engine, or user-interface technology is named here; those choices are implementation-defined and belong to Part B.*

---

## 1. Motivation & problem statement

Federating a simulation — composing multiple independently-built simulation engines into one distributed run — raises three fundamental questions and concerns that any standard in this space has to answer, regardless of which technologies happen to implement it.

### 1.1 Composition

**How is the composition of different simulation engines, acting together as one distributed simulation, actually defined?**

Before anything can run, there has to be a way to describe which simulation components exist, how they connect to each other, and which engine is responsible for which part — a model of the deployed system as data, not something fixed only at integration time by whoever happens to be assembling it.

### 1.2 Interoperability

**Once composed, how do independently-built engines actually interoperate — exchange data, agree on simulated time, align on lifecycle phases together — without every new pairing of engines reinventing its own bespoke handshake?**

Interoperability between engines built by different organizations, in different languages, using different simulation engines, is precisely the problem a standard aims to solve.

### 1.3 Observability

**Once a distributed simulation is composed and running, how do we keep visibility into the whole distributed system — not just inside any one engine — without that observability itself becoming a hidden coupling between components?**

This requires a mechanism to view and inspect the system status independently at the global level. This requires that the various simulationn engines need to share information on their actual status and state. 
 
These three concerns are addressed by introducing eight standardized policies defined in Part A of this document, which can be validated by a reference implementation described in Part B.

These policies shall not be bound to a specific simulation engine, transport, or authoring tool — that independence is fundamental: by having standardized policies, an implementor is able to develop adapters to implement the standard for existing or new simulation engines, and not designing a new protocol from scratch for every simulation pairing. This is the explicit goal of the Federated Simulation Standard, and the standardization concepts and architectural choices proposed in this paper are evaluated against this goal.

---

## 2. Standardization concepts

### 2.1 The governing principle

The Federated Simulation Standard should define **what can be exchanged**: policies, field names, and field semantics. It should not define **how it is exchanged**: transport protocol, wire encoding, addressing scheme, simulation engine, language bindings, or the internal algorithm a simulation kernel uses to arrive at a decision. As long as two or more implementations exchange messages following the same rules, they should be able to interoperate — even if each runs an entirely different simulation engine over an entirely different transport, bridged by a gateway that simply forwards conformant payloads.

### 2.2 Areas requiring standardization

Composing independently-built simulation engines into one distributed simulation touches on several distinct concerns, each of which needs its own standardized contract. The following areas have been identified for standardization:

- **Topology**: the structure of the distributed system itself — what nodes and edges exist, their parameters, and any explicit placement overrides.
- **Capability**: what a simulation engine is able to host, so that placement can be resolved.
- **Assignment**: the resolved outcome of that placement.
- **Time advancement**: a simulation engine's next synchronization time-point announcement, needed to keep simulated time advancing safely across partitions.
- **Edge transaction**: the envelope carrying a cross-partition signal or transaction.
- **Phasing**: a simulation engine's milestone announcement, needed to coordinate construction and teardown across partitions.
- **Control**: a request to start, pause, resume, or stop a run, needed so a federated simulation can be operated without designating a central orchestrator.
- **Telemetry**: a simulation engine's self-reported run state, for observability.

In the following sections these areas are further explained and detailed.

### 2.3 Implication for adapter development

Every simulation engine has its own internal data model, API, and execution semantics. Different engines rarely share any of this by coincidence, and there is no commonly agreed strategy for bridging the differences. Bridging that gap is the job of an *adapter*: an integration concept an implementer builds once, per engine, rather than reinventing a handshake for every other engine it might ever need to interoperate with. This is a broader sense of the word than 7.1's adapter, which refers specifically to the one bound to a single edge; here it covers everything a simulation node implementer needs to build to satisfy all eight policies, of which the 7.1 adapter is one piece. Concretely, a simulation node implementer targeting the Federated Simulation Standard needs to build:

1. Ingestion of the topology schema, sufficient to build a local model.
2. Emission of the capability schema.
3. Ingestion of the assignment schema.
4. Bidirectional handling of the time advancement schema for any edges it owns.
5. Bidirectional handling of the edge transaction schema for any edges it owns.
6. Emission and ingestion of the phase schema.
7. Emission and ingestion of the control schema.
8. Emission of the telemetry schema.

None of this requires adopting any particular transport, simulation kernel, or user interface — those are considered implementaion-defined, see Part B.

### 2.4 A transport- and-protocol-agnostic message bus

Every adapter built (see 2.3) still needs *some* medium to actually carry a published message to whoever is subscribed to it — but the standard does not aim to impose any particular one. This document calls that medium the *message bus*: a generic term for wherever conformant messages are actually published and observed, regardless of what protocol, network topology, or piece of software realizes it underneath.

### 2.5 Simulation view and simulation node roles

This architecture separates two roles, each with a strict, non-overlapping responsibility, summarized in Table 2:

*Table 2. The simulation view and simulation node roles, and what each must never do.*

| Role | Owns | Shall not |
|---|---|---|
| **Simulation view** | The view onto the whole composed system: authors intent (the topology schema) and renders whatever capability, assignment, transaction, and telemetry info the message bus carries back | Execute simulation logic; decide placement; hold state that isn't reconstructible from the bus |
| **Simulation node** | One partition of the deployed graph: builds and executes its assigned subgraph, advertises capability, and publishes the info that flows back to any simulation view | Render a UI; hold authoritative state about the rest of the composed system |

The asymmetry is deliberate and total: **the simulation view is where the distributed system is viewed; the simulation node, or distribution of simulation nodes, is where it is simulated.** No conformant implementation may blur this — a simulation view that starts executing simulation logic, or a simulation node that starts rendering UI, has stepped outside the architecture this document describes, regardless of how that logic got there or how good the reason seemed.

This is also why "simulation view" is singular in name but not in number: any number of simulation views — a desktop UI, a mobile dashboard, an unrelated monitoring tool — can observe the same distributed system at once, each reconstructing its own view independently from the message bus, because none of them holds anything the others don't already have equal access to. Simulation nodes, by contrast, number exactly as many as there are partitions — typically one simulation engine per simulation node, each owning a disjoint slice of the deployed graph (see chapter 3).

### 2.6 Configuration authority

Several of the areas identified in section 2.2 require matching what's requested against what's available to satisfy it — for example, resolving which simulation node should host a given part of the deployed system. This resolution is performed by a *Configuration authority* — not a third architectural role alongside the simulation view and simulation nodes (see 2.5), but a function performed by one or more simulation nodes themselves, and never by the authoring simulation view. The standard deliberately does not define this entity explicitly: it specifies only that a conformant resolution must eventually appear, leaving which mechanism produces it entirely to an implementation. That could be a dedicated stateless configuration service, an elected simulation node leader, or a decentralized bidding protocol over per-node queries — all three are equally conformant choices; Part B walks through one concrete example. Section 5.3 covers what happens when this resolution step fails or must be redone.

### 2.7 The orchestration directive

A simulation view must not act as orchestrator or central controller, under any circumstance — it must never decide placement, timing, or routing for the simulation nodes. It may author intent and render whatever the message bus carries back — nothing more. It must never compute a placement, decide an outcome, gate a transition, or otherwise determine *what happens next*; every such decision belongs to the simulation nodes, never to the view, and the telemetry the simulation view receives must never become the basis for one either. This is not advisory: a simulation view that performs any such action has produced a non-conformant implementation, regardless of whether everything else continues to function. If a feature appears to require the simulation view to decide something, the correct fix is to move that decision among one of the simulation nodes, not to grant the view a one-time exception.

### 2.8 Taxonomy: policy overview

Section 2.2 identified seven areas needing a standardized contract; this section defines each as a policy and maps it onto the entities defined in section 2.5 — which of the simulation view or the simulation nodes produces it, and which consumes it.

*Table 3. The eight standardized policies: who produces, who consumes, and how often.*

| Policy | Produced by | Consumed by | Frequency |
|---|---|---|---|
| Topology | Authoring Simulation View | Configuration authority, Simulation nodes | Once per deploy |
| Capability | Simulation nodes | Configuration authority, Simulation views | On change (sparse) |
| Assignment | Configuration authority | Simulation nodes, Simulation views | Once per resolution |
| Time advancement | Simulation nodes (cross-partition) | Simulation nodes (cross-partition) | Per synchronization interval |
| Edge transaction | Simulation nodes (cross-partition) | Simulation nodes (cross-partition) | Per simulation event |
| Phasing | Simulation nodes | Simulation nodes | Per milestone |
| Control | Authoring Simulation View, Simulation nodes | Simulation nodes | As needed |
| Telemetry | Simulation nodes | Any subscriber | Periodic heartbeat |

Each policy's concrete schema is defined in the following sections.

---

## 3. Topology policy

### 3.1 Introduction

A topology describes the structure of one deployed simulation: which nodes exist, how they connect, and — optionally — which simulation node should host each one. It is the concrete answer to the composition question raised in §1.1: before a federated simulation can run at all, every participant needs a shared, machine-readable description of what's being composed, rather than each engine inferring the system's shape from its own configuration or from out-of-band documentation. The topology schema is exactly that description — authored once by the simulation view as intent, and read by every simulation node to build its own local model of the part it's responsible for.

### 3.2 Policy definition

The structure of the distributed system — a deployable graph, together with its nodes and edges — is defined using the format shown in API definition 1.

*API definition 1. The topology schema and its node/edge sub-structures, in CDDL.*

```cddl
topology = {
  graph_id: tstr,
  run_id: tstr,
  version: uint,
  nodes: [* topology-node],
  edges: [* topology-edge],
}

topology-node = {
  id: tstr,
  type: tstr,
  partition: tstr / null,
  params: { * tstr => any },
}

topology-edge = {
  id: tstr,
  source: tstr,
  sourceHandle: tstr,
  target: tstr,
  targetHandle: tstr,
  quantum: float64,
}
```

Table 4 gives the field-level meaning of each.

*Table 4. Field-by-field definition of the topology schema.*

| Field | Type | Meaning |
|---|---|---|
| `graph_id` | `tstr` | Identifier for this *model* — the graph/topology itself. Stable across reruns and across redeploys that just edit the same model; two deploys with different `nodes`/`edges` but the same `graph_id` are two versions of one model. |
| `run_id` | `tstr` | Identifier for this *execution* of the model. Fresh on every run, even if `graph_id` is unchanged — every other schema (see chapter 14) carries this same `run_id`, never `graph_id`, specifically so a rerun's messages can't be mistaken for the previous run's stale state. |
| `version` | `uint` | Monotonically increasing counter, incremented on every redeploy of `graph_id` — tracks edits to the model, independent of how many times it's been run. |
| `nodes` | `[* topology-node]` | Every node in the graph. |
| `nodes[].id` | `tstr` | Unique identifier for this node within the graph. |
| `nodes[].type` | `tstr` | Factory key a simulation node uses to construct the right local model. |
| `nodes[].partition` | `tstr / null` | Explicit placement override (a `server_id`), or `null` to let it auto-resolve — see 5.1 for how this is resolved. |
| `nodes[].params` | `{ * tstr => any }` | Constructor/configuration arguments, opaque to the schema itself. |
| `edges` | `[* topology-edge]` | Every connection between two nodes. |
| `edges[].id` | `tstr` | Unique identifier for this edge within the graph. |
| `edges[].source` / `target` | `tstr` | The `id`s of the two nodes this edge connects. |
| `edges[].sourceHandle` / `targetHandle` | `tstr` | Named ports on the source/target node. |
| `edges[].quantum` | `float64` | Minimum simulated-time lookahead bound for this edge, required if it crosses a partition boundary (see chapter 6) — not a wall-clock network-latency margin (see 6.2). |

### 3.3 Decomposed addressing — considered and rejected as primary mechanism

An alternative is to publish each node/edge as its own message rather than one atomic snapshot. Reconstructing one *consistent* graph from many independent messages requires either a full sweep or a generation marker — and since simulation nodes generally need the full graph atomically before building their local model regardless, the consistency requirement cancels out the benefit. **Recommendation:** a single atomic topology message per deploy remains part of the standard's semantics, independent of transport.

---

## 4. Capability policy

### 4.1 Introduction

A simulation node's capability is what it declares itself able to host: which node types it can instantiate, and how much headroom it currently has to do so. It exists because placement resolution (§5) needs an input from the simulation node side, not just from the topology side — a node type named in a topology message means nothing until at least one simulation node has said it can actually build that type. Capability is therefore the bottom-up half of resolution: simulation nodes advertise what they can do, independently of any specific deploy, and a configuration authority (see 2.6) matches that advertisement against what's being requested.

### 4.2 Policy definition

Each simulation node advertises its capability using the structure shown in API definition 2.

*API definition 2. The capability schema in CDDL.*

```cddl
capability = {
  server_id: tstr,
  node_types: [* tstr],
  load: float64,
  priority: uint,
}
```

Table 5 gives the field-level meaning of each.

*Table 5. Field-by-field definition of the capability schema.*

| Field | Type | Meaning |
|---|---|---|
| `server_id` | `tstr` | Identifier of the simulation node advertising this capability. |
| `node_types` | `[* tstr]` | The `type` factory keys this simulation node is able to host. |
| `load` | `float64` | Current utilization (e.g. `0`–`1`), used to break ties among multiple capable nodes. |
| `priority` | `uint` | Secondary tie-breaker, consulted when `load` is equal across candidates. |

How this is propagated — push-based presence, polling, or otherwise — is an implementation choice (Part B describes one such mechanism); the **content** — server identity, hostable types, optional load/priority for tie-breaking — is the standardized part.

---

## 5. Assignment policy

### 5.1 Introduction

Partition assignment can be driven top-down (explicit user placement override, part of the topology schema) or bottom-up (capability advertised by simulation nodes), and both inputs feed one resolution step regardless of which configuration mechanism performs it (see 2.6). The user assigns a node to a specific server via the authoring simulation view by setting an explicit placement override on the topology node, published as part of intent; an explicit value is absolute and always wins over auto-resolution. Resolving the override against a node's advertised capability is the configuration authority's job (see 2.6), not the simulation view's.

Why does the resolved outcome need its own schema at all, rather than just being computed locally from topology and capability? Because the override on the topology node is *intent* (what the user asked for), while the outcome is a *decision* (what actually happened), and the two can differ. A node overridden to a `server_id` that doesn't exist, or can't host that node's type, resolves to `unresolved` while the topology schema still carries the original request unchanged. Keeping the override in topology means that the request survives even while unsatisfiable — available to resolve against the moment a matching simulation node appears — rather than being lost the instant it can't be satisfied. It's also why a simulation node going offline mid-run (see 5.3) only ever changes the assignment side: the user's request hasn't changed just because a server died, so there's nothing for the topology schema to update. A simulation view renders these fields directly from the two schemas; it never computes them locally (see 2.7). Part B will show how a reference implementation user interface could represent these fields internally.

### 5.2 Policy definition

A resolved placement is published using the structure shown in API definition 3.

*API definition 3. The assignment schema in CDDL.*

```cddl
assignment = {
  node_id: tstr,
  server_id: tstr / null,
  resolution: "explicit" / "auto" / "unresolved",
}
```

Table 6 gives the field-level meaning of each.

*Table 6. Field-by-field definition of the assignment schema.*

| Field | Type | Meaning |
|---|---|---|
| `node_id` | `tstr` | The topology node this assignment resolves. |
| `server_id` | `tstr / null` | The simulation node hosting this node; `null` when `resolution` is `"unresolved"`. |
| `resolution` | `"explicit" / "auto" / "unresolved"` | How `server_id` was determined — see 5.1 and 5.3. |

### 5.3 Conflict and failure handling

Resolution doesn't always succeed cleanly on the first attempt, and the system it resolves against isn't static — simulation nodes can come and go while a run is in progress. Two distinct situations follow from this: a *conflict*, where the available capability doesn't cleanly match what's requested (none, or more than one, simulation node qualifies), and a *failure*, where a previously resolved simulation node disappears mid-run. Neither is treated as fatal to the deploy as a whole; both resolve to a republished assignment reflecting the new state, which any simulation view picks up the same way it picks up any other assignment update.

Table 7 covers both cases:

*Table 7. How partition-resolution conflicts and simulation node failures are handled.*

| Condition | Resolution |
|---|---|
| No simulation node advertises a matching type | `resolution: "unresolved"`; pre-deploy validation rejects deploy |
| Multiple simulation nodes advertise the same type | Resolved via `load`/`priority` in the capability message, or left for explicit pinning |
| A simulation node goes offline mid-run | Its capability/presence disappears; dependent assignments are recomputed and re-published; affected nodes flip to `unresolved` live in the simulation view |

---

## 6. Time advancement policy

### 6.1 Introduction

Each simulation node's simulation clock advances independently of every other node's — and independently of wall-clock time, since a node may run far faster or slower than real time. If simulation node A is at simulated time *t=50ns* and simulation node B is at *t=80ns*, a signal change at A's *t=52ns* propagating to B may arrive after B has already committed past that point — a causality violation.

A second, distinct risk comes from the network itself, and it isn't about latency *magnitude* — it's about delivery *order*. Two message categories are involved: `transaction` (the actual data) and `time` (an announcement that it's safe to advance). These travel independently, with no guaranteed relative ordering between them. A small announcement could overtake a larger, earlier-sent data message in transit, letting a peer cross a synchronization point before the data it depended on has actually arrived — a lost update, regardless of how large or small the network latency happens to be.

### 6.2 Policy definition

A simulation node's synchronization announcement uses the structure shown in API definition 4.

*API definition 4. The time advancement schema in CDDL.*

```cddl
time = {
  run_id: tstr,
  server_id: tstr,
  next_sync_time_sec: float64,
}
```

Table 8 gives the field-level meaning of each.

*Table 8. Field-by-field definition of the time advancement schema.*

| Field | Type | Meaning |
|---|---|---|
| `run_id` | `tstr` | Identifies which deployed graph/run this announcement belongs to. |
| `server_id` | `tstr` | The simulation node making the announcement. |
| `next_sync_time_sec` | `float64` | The simulated time (sec) up to which this simulation node guarantees every `transaction` message it intends to send has already been published — see 7.4 for the delivery-ordering requirement this depends on. |

`next_sync_time_sec` is deliberately phrased as "the next point at which this simulation node might affect a peer," not "the next event," so it applies equally to a discrete-event kernel's next scheduled event, a continuous solver's next communication/macro-step boundary, or any other stepping discipline's next checkpoint. Any conformant simulation node must be able to publish and consume this schema.

What actually makes this safe is a **delivery-ordering guarantee, not a wall-clock latency margin**: a simulation node may only publish a `time` advancement announcement for time T after every `transaction` message it intends to send with an effective time at or before T has already been published, and the binding must preserve that publish order as delivery order for any node depending on it. A fixed `quantum` cannot substitute for this. Simulated time is decoupled from wall-clock time — a node may run at any multiple of real time — so a margin expressed in simulated seconds cannot be meaningfully compared against a latency measured in wall-clock seconds; they are quantities in two different domains, and no amount of matching units bridges that without also knowing each node's real-time execution factor, which nothing in this architecture tracks. `quantum` (see 3.2) serves a different, narrower purpose instead: it is the simulated-time lookahead bound the synchronization algorithm itself uses to decide how far a node may advance before checking in (see 6.3) — a property of the model's coupling delay, not of the network.

### 6.3 The synchronization algorithm is not standardized

What a simulation node does with peers' `next_sync_time_sec` announcements — a conservative lock-step barrier, an optimistic scheme with rollback, or something else — is an implementation choice, as long as it respects the `quantum` lookahead bound from the topology schema, the delivery-ordering guarantee between `transaction` and `time` (see 6.2), and emits/consumes the time schema for any interoperating peers. Part B describes one such algorithm in detail.

---

## 7. Edge transaction policy

### 7.1 Introduction

Every edge in the topology graph requires some sort of translation between the simulation nodes: an egress half at the source node, an ingress half at the target node. What varies per edge is only the data type and local binding — the standardized part is the envelope they exchange; the binding to any particular node-specific data object or engine-specific API is implementation-defined.

### 7.2 Policy definition

An edge transaction exchange uses the structure shown in API definition 5.

*API definition 5. The edge transaction schema in CDDL.*

```cddl
transaction = {
  edge_id: tstr,
  txn_id: tstr,
  command: "WRITE" / "READ",
  delay_sec: float64,
  address: uint,
  data_type: transaction-data-type,
  data: transaction-data,
  ? ext: { * tstr => any },
}
```

Table 9 gives the field-level meaning of each.

*Table 9. Field-by-field definition of the edge transaction schema.*

| Field | Type | Meaning |
|---|---|---|
| `edge_id` | `tstr` | The topology edge this transaction is carried over. |
| `txn_id` | `tstr` | Correlates a `READ` with its eventual response; ignored for `WRITE`. |
| `command` | `"WRITE" / "READ"` | `WRITE` is fire-and-forget; `READ` expects a response matched by `txn_id`. |
| `delay_sec` | `float64` | Simulated-time delay to apply before the receiving simulation node acts on this transaction. |
| `address` | `uint` | Port/offset address on the target node; meaning is simulation kernel-defined. |
| `data_type` | `transaction-data-type` | Wire type tag the receiver uses to select a codec; canonical values are standardized in see 7.3. |
| `data` | `transaction-data` | The payload value; its shape is pinned down by `data_type` via the registry in section 7.3. |
| `ext` | `{ * tstr => any }` (optional) | Side-channel metadata (e.g. routing or priority hints), not interpreted by the schema itself. |

This is the centerpiece standardized contract for data exchange at the edges. `command` plus `txn_id` carry the full correlation needed for request/response matching — no phase state machine is required at the schema level. `ext` lets implementors or applications attach routing or priority hints without any simulation engine-specific dependency.

### 7.3 Data type registry

`data_type` and `data` only achieve real interoperability if every implementation agrees on what each `data_type` string means — otherwise two independently-built simulation nodes could each invent their own tag for "this is a 16-bit unsigned integer" and silently disagree. This registry is the standardized answer: a fixed set of canonical `data_type` values and the exact CDDL shape `data` must take for each, given in API definition 6.

*API definition 6. The canonical data type registry in CDDL.*

```cddl
; Canonical data_type values and the shape `data` must take for each.
transaction-data-type = "bool" / "int8" / "int16" / "int32" / "int64"
                / "uint8" / "uint16" / "uint32" / "uint64"
                / "float32" / "float64" / "bytes"

int8   = -128..127
int16  = -32768..32767
int32  = -2147483648..2147483647
int64  = -9223372036854775808..9223372036854775807
uint8  = 0..255
uint16 = 0..65535
uint32 = 0..4294967295
uint64 = 0..18446744073709551615

transaction-data = bool / int8 / int16 / int32 / int64
          / uint8 / uint16 / uint32 / uint64
          / float32 / float64 / bstr
```

Table 10 spells out what each canonical type means and its notes:

*Table 10. The canonical `data_type` values and the CDDL shape `data` takes for each.*

| `data_type` | Shape of `data` | Notes |
|---|---|---|
| `bool` | `bool` | — |
| `int8` / `int16` / `int32` | integer in range | — |
| `int64` | integer in range | CBOR's major type 1 represents 64-bit signed integers natively and exactly — no precision loss, unlike JSON's number type past 2^53. A binding that chooses to encode `transaction` as JSON instead of CBOR must represent `int64`/`uint64` as a decimal string instead, to avoid that precision loss; this is a binding-level encoding concern, not part of the canonical shape. |
| `uint8` / `uint16` / `uint32` | integer in range | — |
| `uint64` | integer in range | Same JSON caveat as `int64`, via CBOR's major type 0. |
| `float32` / `float64` | floating-point | — |
| `bytes` | `bstr` | Native CBOR byte string; a binding encoding `transaction` as JSON instead would represent this as a base64 string, since JSON has no native byte-string type. |

A binding **may** define additional, engine-specific `data_type` values for structured or composite payloads beyond this list (e.g. a fixed-layout struct specific to one simulation engine). Doing so is conformant, but the shape of `data` for any such value is then a private agreement between the specific simulation nodes that understand it — not something this standard guarantees a third, independently-built implementation can interpret. Sticking to the canonical types above is what gives an edge guaranteed cross-implementation interoperability; anything else trades that guarantee for engine-specific expressiveness.

### 7.4 Limitations

- **No direct-memory interface.** Any shared-memory-pointer optimization is inherently local to a single process and out of scope for a cross-partition, schema-based exchange.
- **No pipelining at the schema level.** The schema correlates one request to one response via `txn_id`; whether a given binding allows multiple outstanding in-flight transactions per edge is a binding-level concern, not something the schema mandates or precludes.
- **Delivery-ordering dependency on time advancement.** A `transaction` message and any later `time` advancement announcement from the same sender must be delivered to a given peer in the order they were published (see 6.2). The schema itself doesn't encode or enforce this; it's a binding-level requirement, satisfied differently by different transports.

---

## 8. Phasing policy

### 8.1 Introduction

Chapter 6 time schema coordinates simulated-time advancement once a run is already executing. It says nothing about the milestones before and after that: has every simulation node finished building its local model and is ready to begin; has every simulation node finished running and may now report results and tear down. The telemetry schema's `run_state` field (see 10.2) gives observability into which phase a node currently believes itself to be in, but observability is not coordination (see 2.7), telemetry must never become the basis for a decision, so nothing may use `run_state` to gate a transition the way a barrier gates simulated time. This gap mirrors a distinction IEEE 1516 (HLA) has drawn for decades: its time management services and its separate synchronization-point services are kept deliberately apart, because federated simulation needs both, and conflating them causes exactly the kind of accidental coupling this document has avoided elsewhere.

### 8.2 Policy definition

A milestone announcement uses the structure shown in API definition 7.

*API definition 7. The phase schema and its extensible `lifecycle-phase` socket type, in CDDL.*

```cddl
phase = {
  run_id: tstr,
  server_id: tstr,
  phase: lifecycle-phase,
  ready: bool,
}

$lifecycle-phase /= "elaboration" / "before_end_of_elaboration" / "end_of_elaboration"
                   / "start_of_simulation" / "running" / "paused"
                   / "end_of_simulation" / "stopped"
```

Table 11 gives the field-level meaning of each.

*Table 11. Field-by-field definition of the phase schema.*

| Field | Type | Meaning |
|---|---|---|
| `run_id` | `tstr` | Identifies which deployed graph/run this announcement belongs to. |
| `server_id` | `tstr` | The simulation node making the announcement. |
| `phase` | `lifecycle-phase` | Which canonical phase (see 9.3) this announcement concerns. |
| `ready` | `bool` | Whether this node has reached `phase` and considers itself ready to proceed past it. |

### 8.3 Canonical phases

The canonical phase names are deliberately the same vocabulary SystemC's own `sc_status` enum already uses for its elaboration and simulation lifecycle (IEEE 1666), rather than inventing parallel terminology — Part B maps this schema directly onto SystemC's phase callbacks, with no semantic translation gap to maintain. Table 12 lists the full correspondence.

*Table 12. The canonical phase names and their SystemC `sc_status` counterparts.*

| Phase | Meaning | SystemC `sc_status` counterpart |
|---|---|---|
| `elaboration` | Module hierarchy under construction. | `SC_ELABORATION` |
| `before_end_of_elaboration` | Still constructing; late additions (ports, sub-modules) still permitted. | `SC_BEFORE_END_OF_ELABORATION` |
| `end_of_elaboration` | Construction complete; hierarchy and bindings are final. | `SC_END_OF_ELABORATION` |
| `start_of_simulation` | Final setup immediately before time begins advancing. | `SC_START_OF_SIMULATION` |
| `running` | Executing; simulated time advancing under a time schema. | `SC_RUNNING` |
| `paused` | Temporarily yielded, simulated time unchanged. | `SC_PAUSED` |
| `end_of_simulation` | Run has reached its termination condition; final reporting. | `SC_END_OF_SIMULATION` |
| `stopped` | Fully torn down; no further activity expected. | `SC_STOPPED` |

`$lifecycle-phase` is declared as a CDDL type socket (extended here via `/=`), not a closed choice, so a simulation kernel without an equivalent breakdown may collapse several of these into one it does support, and a simulation kernel needing a finer-grained breakdown (e.g. an explicit checkpoint/restore step) may add to the set without touching this schema.

### 8.4 Coordination pattern

What a simulation node does with peers' `phase` announcements is, like the time synchronization algorithm (see chapter 6), is not standardized — only the schema and the requirement that announcements be honest are. The natural pattern mirrors the time barrier: each node announces `ready: true` for its current phase once it has reached it, and locally observes when every other node currently part of the run has done the same, then advances on its own — decentralized, no central orchestrator, consistent with section 2.7.

Not every phase needs to be a hard gate. `elaboration`→`start_of_simulation` and `end_of_simulation`→`stopped` are natural rendezvous points worth blocking on, since proceeding early genuinely risks acting on an incomplete topology or tearing down before peers have finished reporting. `running` and `paused`, by contrast, are typically just observed rather than gated — a node's own time advancing activity (see chapter 6) already gives continuous evidence that its peers are running, so a separate blocking rendezvous adds little. Whether a binding enforces strict gating or treats some phase announcements as advisory-only is an implementation choice; for a single-node deployment with no peers to rendezvous with, phase coordination degenerates to a no-op.

## 9. Control policy

### 9.1 Introduction

The phase policy (see chapter 9) let a simulation node report where it has gotten to. This policy has no control capabilities, that is, offers no means to start, pause, resume, or stop a distributed simulation. A dedicated control policy is introduced to handle these specific aspects.

A control request is *intent*, not a decision — in exactly the sense a topology placement override is intent (see 5.1): authoring one doesn't decide anything, any more than pressing a pause button decides that every node is actually free to pause this instant. Whether, when, and how the request is actually honored is for the simulation nodes to work out among themselves, using the same decentralized coordination already used for phase transitions (see 8.4) — never something the requester dictates. A simulation view, or any simulation node, may publish a request; none of them are thereby granted authority over the outcome (see 2.7).

### 9.2 Policy definition

A control request uses the structure shown in API definition 8.

*API definition 8. The control schema in CDDL.*

```cddl
control = {
  run_id: tstr,
  request_id: tstr,
  command: "start" / "pause" / "resume" / "stop",
}
```

Table 13 gives the field-level meaning of each.

*Table 13. Field-by-field definition of the control schema.*

| Field | Type | Meaning |
|---|---|---|
| `run_id` | `tstr` | Identifies which deployed graph/run this request concerns. |
| `request_id` | `tstr` | Unique identifier for this request, allowing its eventual outcome to be correlated against subsequent `phase` announcements. |
| `command` | `"start" / "pause" / "resume" / "stop"` | The requested transition. Maps onto the canonical phases (see 9.3) as a request toward `start_of_simulation`/`running`, `paused`, `running`, or `end_of_simulation`/`stopped` respectively — never a phase value itself. |

### 9.3 Scope and resolution

This version of the schema deliberately omits any field naming which node, partition, or subset of the run a request targets — every request is graph- and run-wide. This is a narrower starting point than placement and phase, both of which are already per-node; whether finer-grained control (pausing one partition while others continue) is something a future revision should add is an open question (see chapter 11).

Resolving a request into actual phase transitions is not standardized any more than placement resolution or phase coordination is. The natural pattern mirrors both: each simulation node observes the request, decides locally whether and when it is safe to honor it, and reports the outcome the same way it always does — through `phase` (see 9.2), not through this schema. `control` only ever carries the request; it is never itself evidence that a transition occurred.

---

## 10. Telemetry policy

### 10.1 Introduction

Telemetry is introduced to address the concern of observability: information about the simulation infrastructure itself — run state, simulated time, time advancement notification, peer/simulation node presence — distinct from topology, capability, and assignment info, and from transaction data, and purely observational by design.

No single "global summary" message should be published by a coordinator that pre-aggregates telemetry across all partitions — that reintroduces centralized authority in telemetry form, regardless of how cleanly it's schematized. Telemetry remains decentralized per-partition; every consumer aggregates independently.

Rather than a simulation node self-reporting a peer count (which can drift), any observer should derive peer/simulation node counts by querying or subscribing to whatever presence mechanism the binding offers. The count becomes a computed view, not a value any component maintains.

### 10.2 Policy definition

A simulation node's self-reported status uses the structure shown in API definition 9.

*API definition 9. The telemetry schema in CDDL.*

```cddl
telemetry = {
  run_id: tstr,
  server_id: tstr,
  run_state: "initializing" / "running" / "paused" / "stopped" / "error",
  sim_time_sec: float64,
  quantum_sec: float64,
  next_sync_time_sec: float64,
  local_node_count: uint,
  active_edge_count: uint,
  wall_clock_ts: uint,
}
```

Table 14 gives the field-level meaning of each.

*Table 14. Field-by-field definition of the telemetry schema.*

| Field | Type | Meaning |
|---|---|---|
| `run_id` | `tstr` | Identifies which deployed graph/run this telemetry belongs to. |
| `server_id` | `tstr` | The simulation node reporting this telemetry. |
| `run_state` | enum | Lifecycle state of this simulation node — `initializing` (building its local model from the topology), `running`, `paused`, `stopped`, or `error`. |
| `sim_time_sec` | `float64` | This simulation node's current simulated time. |
| `quantum_sec` | `float64` | The lookahead window currently in use by this node's synchronization algorithm (see 6.3). |
| `next_sync_time_sec` | `float64` | The `next_sync_time_sec` most recently announced by this node (see 6.2). |
| `local_node_count` | `uint` | Number of topology nodes currently hosted by this simulation node. |
| `active_edge_count` | `uint` | Number of edges currently active for this simulation node. |
| `wall_clock_ts` | `uint` | Real-world timestamp (epoch milliseconds) this telemetry was published, used to detect staleness. |
| `wall_clock_ts` lets any subscriber detect staleness without a separate presence mechanism specifically for this purpose. |

---

## 11. Open issues / Discussion topics

- **Conformance testing.** A reference test suite — feed a known sequence of messages, check correct behavior — would let independently-built adapters validate against the standard without needing access to any particular reference implementation.
- **Binding proliferation.** As more transports adopt these schemas, canonical binding guidance per transport will likely be needed as companion documents, separate from the schema definitions themselves.
- **Schema-vs-encoding boundary in practice.** It's worth empirically validating that the proposed schemas survive a variety of encodings without semantic loss, before treating "encoding is free" as proven rather than assumed.
- **Control authority and scope.** The control policy (see chapter 9) lets a request for a phase transition be authored without designating a central orchestrator, consistent with the directive from section 2.7 — but exactly who is authorized to issue one, whether a future revision should let a request target a single node or partition rather than the whole run, and how simultaneous or conflicting requests get resolved among the simulation nodes themselves, are all unresolved. Whether resolution needs its own quorum mechanism analogous to phase's (see 8.4), or can simply piggyback on it, is likewise open.

---

# Part B — Reference implementation

*Everything in this part describes a possible reference implementation to validate the standardized schema's defined in Part A, and to confirm these APIs are sufficient and practical. Specific technologies — a graph-editing UI, a pub/sub transport, a simulation engine — are named here deliberately, and only here. None of these choices are part of the standard.*

---

## 12. Implementation choices overview

This section maps the abstract simulation view and simulation node roles defined in Part A onto a concrete technology. This reference implementation applies an ordinary client-server architecture to realize them — the same split most software engineers already know informally as "frontend" and "backend": the simulation view is implemented as a client, frontend application using Svelte Flow. The simulation node is implemented as a backend process running a SystemC simulator on a server machine. The message bus connecting the simulation view and simulation node is implemented using Zenoh. Figure 1 shows the diagram of the reference implementation.

*Figure 1. The reference implementation showing the frontend (Svelte Flow), backend (SystemC) and message bus (Zenoh)*

```
┌──────────────────────┐        ┌───────────────────────┐         ┌────────────────────────┐
│   Svelte Flow (UI)   │  WS    │   Zenoh router(s)     │  zenoh  │  SystemC backend(s)    │
│                      │◄──────►│  + remote-api plugin  │◄───────►│  (one per partition,   │
│  - graph authoring   │        │  (zenoh-bridge-       │         │   one or more servers) │
│  - live rendering    │        │   remote-api)         │         │                        │
└──────────────────────┘        └───────────────────────┘         └────────────────────────┘
```

**Svelte Flow** is a web-based frontend application that renders the graph, lets the user author and edit nodes/edges, and renders live state arriving over subscriptions. It never computes placement, never decides timing, and never holds simulation state that isn't also reconstructible from the message bus alone (see chapter 2). Internally, it stores the standardized topology/assignment fields (see 5.1) as plain reactive node data, shown in Example 1:

*Example 1. How the reference Svelte Flow UI stores the standardized topology/assignment fields locally.*

```js
node.data = {
  partition: null,            // explicit override — null means "let it auto-resolve"
  resolvedPartition: "srv-b", // populated from an assignment message, read-only in the UI
  resolution: "auto"          // "explicit" | "auto" | "unresolved"
}
```

**Zenoh** is the transport binding chosen for this implementation. It carries every policy (see chapter 3), each in its own namespace with its own QoS profile. Because web-browsers cannot open native Zenoh transport, the Svelte Flow application connects via `zenoh-ts` over WebSocket to a `zenoh-bridge-remote-api` instance — a statically-linked `zenohd` with the remote-api plugin built in.

**SystemC backends** are where simulation executes in this implementation. Each owns one partition, advertises capability, builds its local module hierarchy from a deployed subgraph, executes the simulation, and emits both cross-partition transaction and telemetry messages, all in schema-conformant form.

Table 15 summarizes every technology choice made above, and the rationale for keeping each out of the standard.

*Table 15. Every technology choice made in this reference binding, and why it isn't part of the standard.*

| Concern | Choice in this implementation | Why it's not part of the standard |
|---|---|---|
| Transport and addressing | Zenoh | Any pub/sub or pub/sub-plus-query transport can carry the same schemas |
| Wire encoding | JSON (control plane) / CBOR (transaction data) | Schemas define fields and semantics, not bytes on the wire |
| Simulation kernel | SystemC | The schemas describe abstract simulation concepts any kernel can produce or consume |
| UI / graph editor | Svelte Flow | Any client capable of subscribing to and publishing conformant messages qualifies |
| Configuration authority | Zenoh | The standard requires only that a conformant assignment message eventually appears |
| Capability/presence propagation | Zenoh liveliness tokens | The standard requires only that conformant capability/presence information becomes available |

---

## 13. Topology deployment & build

The encoding used to serialize each schema in this implementation: JSON for topology/capability/assignment/telemetry (low-frequency, debuggability matters) and CBOR for edge transactions (high-frequency, compactness matters). A different conformant implementation may choose differently as long as the same fields and semantics survive the round trip.

Concretely, an instance of each Part A schema looks like this once encoded as JSON (Examples 2–10; the `transaction` instance is shown in JSON for readability, even though this implementation actually carries it as CBOR binary message):

**Topology** (`topology`):
*Example 2. A topology message encoded as JSON.*

```json
{
  "graph_id": "graph-7",
  "run_id": "run-42",
  "version": 7,
  "nodes": [
    { "id": "n1", "type": "adder", "partition": null, "params": { "width": 16 } },
    { "id": "n2", "type": "register", "partition": "srv-b", "params": { "init": 0 } }
  ],
  "edges": [
    { "id": "e17", "source": "n1", "sourceHandle": "out", "target": "n2", "targetHandle": "in", "quantum": 4e-9 }
  ]
}
```

**Capability** (`capability`):
*Example 3. A capability message encoded as JSON.*

```json
{ "server_id": "srv-b", "node_types": ["adder", "register"], "load": 0.42, "priority": 1 }
```

**Assignment** (`assignment`):
*Example 4. An assignment message encoded as JSON.*

```json
{ "node_id": "n1", "server_id": "srv-a", "resolution": "auto" }
```

**Time advancement** (`time`):
*Example 5. A time advancement message encoded as JSON.*

```json
{ "run_id": "run-42", "server_id": "srv-a", "next_sync_time_sec": 1.852e-4 }
```

**Edge transaction** (`transaction`):
*Example 6. An edge transaction message, shown as JSON for readability (carried as CBOR on the wire in this implementation).*

```json
{
  "edge_id": "e17",
  "txn_id": "a1f3",
  "command": "WRITE",
  "delay_sec": 4e-9,
  "address": 0,
  "data_type": "uint16",
  "data": 1024,
  "ext": { "priority": 2 }
}
```

**Control** (`control`):
*Example 7. A control message encoded as JSON.*

```json
{ "run_id": "run-42", "request_id": "req-9", "command": "pause" }
```

**Phase** (`phase`):
*Example 8. A phase message encoded as JSON.*

```json
{ "run_id": "run-42", "server_id": "srv-a", "phase": "end_of_elaboration", "ready": true }
```

**Telemetry** (`telemetry`):
*Example 9. A telemetry message encoded as JSON.*

```json
{
  "run_id": "run-42",
  "server_id": "srv-b",
  "run_state": "running",
  "sim_time_sec": 1.842e-4,
  "quantum_sec": 1e-6,
  "next_sync_time_sec": 1.852e-4,
  "local_node_count": 14,
  "active_edge_count": 6,
  "wall_clock_ts": 1772035200123
}
```

On receiving a `topology` message, each SystemC backend builds its local module hierarchy by mapping `node.type` to a factory key, instantiating with `node.params`, and binding `edges` either directly (both endpoints local) or through an adapter (see chapter 17). Because SystemC's module hierarchy is fixed during elaboration, before `sc_start()`, any topology change requires a full restart of the affected partition's backend process — a structural constraint of this simulation kernel, not of the topology schema itself, which is designed to make incremental deploys possible in a future schema version regardless of which simulation engine consumes it.

---

## 14. Transport and configuration

### 14.1 Transport keyspace & QoS 

The eight abstract policies specified in Part A are mapped onto Zenoh's keyspace and QoS model. A different transport binding (MQTT topics, Kafka topics and partitions, a plain WebSocket relay with application-level routing) would map the same eight policies onto its own addressing scheme. Note that each policy uses its own key/topic, such that a subscriber knows which of the eight schemas to validate against.

Every key below lives under the `fss/` prefix — a fixed namespace root chosen so this binding's keys are trivially distinguishable from anything else that might share the same Zenoh router. To support future updates of the standard, a version scheme `v1` is incorporated in the topic name. `<run_id>` is the value of the `run_id` field every schema carries (see 3.2): one *execution* — with its own configuration authority, simulation nodes, and message traffic — is one `run_id`, fresh every time the same graph is rerun, and every key for that execution is scoped under it. This is deliberately not `graph_id` (the model's own stable identity, unchanged across reruns): scoping keys by `run_id` instead means two unrelated runs sharing the same router never collide, and a rerun's fresh subscribers never accidentally pick up retained state — a liveliness token, a `phase` announcement — left over from a previous, unrelated execution of the same model. A subscriber can isolate one run's traffic entirely by subscribing to `fss/v1/<run_id>/**`. Example 10 lists every key this binding actually uses. Example 11 shows some convenience endpoints.

*Example 10. The Zenoh key expression for every message category in this binding's keyspace.*

| Policy | Zenoh binding |
|---|---|
| Topology | `fss/v1/<run_id>/topology` |
| Capability | `fss/v1/<run_id>/capability/<server>/<type>` |
| Assignment | `fss/v1/<run_id>/assignment/<node_id>` |
| Time advancement | `fss/v1/<run_id>/time/<server_id>` |
| Edge transaction | `fss/v1/<run_id>/transaction/<edge_id>` |
| Control | `fss/v1/<run_id>/control` |
| Phase | `fss/v1/<run_id>/phase/<server_id>` |
| Telemetry | `fss/v1/<run_id>/telemetry/<server_id>` |

*Example 11. The Zenoh key expression for every message category in this binding's keyspace.*

| Feature | Zenoh binding | Description |
|---|---|---|
| Validation | `fss/v1/<run_id>/validate` | Pre-deploy validation (queryable)
| Backend presence | `fss/v1/<run_id>/liveliness/<server_id>` | run-level backend presence |
| Bidding | `fss/v1/<run_id>/bid/<node_id>` | decentralized bidding as chosen configuration mechanism (see 14.2) | 

Table 16 gives the reliability and priority treatment applied to each:

*Table 16. Reliability and priority treatment for each message category in this binding's Zenoh keyspace.*

| Category | Reliability | Priority | Rationale |
|---|---|---|---|
| Topology | Reliable | Normal | Infrequent, must not be lost |
| Capability | Liveliness | Normal | Presence-driven, not value-driven |
| Assignment | Reliable | Normal | Authoritative, must not be lost |
| Time advancement | Reliable | High | Correctness-critical, time-sensitive |
| Edge transaction | Reliable | High | Correctness-critical, time-sensitive |
| Control | Reliable | Normal | Infrequent commands, must not be lost |
| Phase | Reliable | Normal | Infrequent milestones, must not be lost, not time-critical between milestones |
| Telemetry | Best-effort | Low | Observational, loss-tolerant |

### 14.2 Configuration authority

Section 2.6 deliberately leaves *how* placement gets resolved unfixed — a dedicated service, an elected leader, or decentralized bidding are all equally conformant. This implementation uses decentralized bidding, since it needs no additional component beyond the simulation nodes already in the run, consistent with this architecture's stance against introducing a central decision-maker (see 2.7). The mechanism uses Zenoh's queryable pattern and the `fss/v1/<run_id>/bid/<node_id>` key already reserved for it in Appendix B.

For every topology node without an explicit `partition` override, once it's known which simulation nodes have advertised matching `capability` for that node's `type`:

1. A query is issued on `fss/v1/<run_id>/bid/<node_id>` — by whichever simulation node deploys first and notices the unresolved node, or by the authoring simulation view itself; either is fine, since issuing a query is a request, not a decision (see 2.7).
2. Only simulation nodes that actually advertised that `type` respond at all — a node that can't host it simply doesn't reply.
3. Each responding node replies with its current `load` (already part of the capability schema, see chapter 4) as its bid.
4. The simulation node with the lowest `load` wins, and — critically — **publishes the `assignment` message itself**. No third party computes or announces the result on its behalf.

Example 12 traces this sequence concretely for one node:

*Example 12. The decentralized bidding query/reply/publish sequence resolving one node's placement.*

```
query  fss/v1/<run_id>/bid/n7
reply  srv-a: { load: 0.61 }
reply  srv-c: { load: 0.18 }      ← lowest load
                                    srv-c now publishes:
publish fss/v1/<run_id>/assignment/n7
        { node_id: "n7", server_id: "srv-c", resolution: "auto" }
```

This satisfies the requirement described in section 2.6 — a conformant `assignment` message eventually appears — while keeping the decision entirely among the simulation nodes themselves, never in the simulation view or any standalone service. A different deployment is free to swap in a dedicated configuration service or an elected leader instead; nothing here narrows what Part A already permits, this is one way of satisfying it concretely.

---

## 15. Time synchronization and advancement

This implementation uses a conservative lock-step barrier: each backend may freely simulate up to its own next scheduled boundary-edge time, then blocks until every other backend has published a `next_sync_time_sec` at least that large — decentralized, with no coordinator required.

The delivery-ordering requirement (see 6.2) is satisfied here using Zenoh's per-publisher ordering guarantee on a reliable session: a single backend process publishes both its `transaction` messages and its own `time` advancement announcements, and Zenoh preserves send order as delivery order from one publisher to any given subscriber. That leaves only a local, in-process guarantee to enforce — every `transaction` publish for the current synchronization round must be handed to the transport *before* the corresponding `time` advancement announcement — which is a program-order property within one backend, not a network round trip or a latency margin.

`tlm::tlm_global_quantum` / `tlm_utils::tlm_quantumkeeper` solves a related but distinct, *intra-process* problem: how far a single thread may run ahead of its own simulation kernel before yielding back. The distributed quantum solves a different axis — how far one *backend* may run ahead of another. A parallel class mirroring the quantumkeeper API, backed by the time advancement schema instead of the local simulation kernel, keeps the contract idiomatic for SystemC users without conflating the two concerns, shown in Example 13:

*Example 13. The `DistributedQuantumKeeper` class implementing the lock-step quantum algorithm in SystemC.*

```cpp
class DistributedQuantumKeeper {
  sc_time local_quantum;
  sc_time local_time;
public:
  bool need_sync() { return local_time >= local_quantum; }
  void advance(sc_time dt) { local_time += dt; }
  void sync() {
    flush_pending_transaction_sends();  // this round's data must be in flight before announcing
    publish_time_advancement(sc_time_stamp() + local_quantum);
    wait(time_advance_cleared_event);   // async_notify()'d once min(all peers) clears
    local_time = SC_ZERO_TIME;
  }
};
```

This binding uses TLM-2.0's loosely-timed (LT) style: a blocking `b_transport`-style call suspends only the *calling SystemC process* via `wait()`, a cooperative yield — not the simulation kernel or the partition as a whole. The kernel keeps scheduling every other process while that one is parked, so `sync()` above can safely block its caller without freezing the local simulation.

`sc_event::async_notify()` is the IEEE 1666 mechanism for waking an `SC_THREAD`/`SC_METHOD` from outside the kernel thread — required both when a edge transaction arrives on a transport callback thread, and when the time-tracking subscriber determines the minimum peer time has advanced. This wiring, like the rest of this section, is specific to a SystemC-based backend; any other simulation engine would implement the equivalent thread-safety mechanism appropriate to its own runtime, while still emitting and consuming the same `time` advancement schema.

---

## 16. Phasing

This implementation publishes a `phase` message from inside each of SystemC's four phase callbacks (`before_end_of_elaboration()`, `end_of_elaboration()`, `start_of_simulation()`, `end_of_simulation()`), plus at the points where the kernel transitions into `SC_RUNNING`, `SC_PAUSED`, and `SC_STOPPED` — a direct, one-to-one mapping onto section 8.3 canonical phase names, since this binding's reference kernel is the same one those names were drawn from, shown in Example 14:

*Example 14. Publishing phase announcements from SystemC's elaboration and simulation callbacks.*

```cpp
void TopLevel::before_end_of_elaboration() {
  publish_phase("before_end_of_elaboration", /*ready=*/true);
}
void TopLevel::end_of_elaboration() {
  publish_phase("end_of_elaboration", /*ready=*/true);
}
void TopLevel::start_of_simulation() {
  wait_for_phase_quorum("end_of_elaboration");   // block until every peer has reported in
  publish_phase("start_of_simulation", /*ready=*/true);
}
void TopLevel::end_of_simulation() {
  publish_phase("end_of_simulation", /*ready=*/true);
}
```

`sc_main()` gates the call to `sc_start()` on a quorum of `start_of_simulation` announcements, and gates process exit on a quorum of `stopped` announcements — the two hard rendezvous points identified in section 8.4, shown in Example 15:

*Example 15. Gating `sc_start()` and process exit on a quorum of phase announcements.*

```cpp
int sc_main(int argc, char* argv[]) {
  build_local_model_from_topology();
  wait_for_phase_quorum("start_of_simulation");
  sc_start();
  publish_phase("stopped", /*ready=*/true);
  wait_for_phase_quorum("stopped");
  return 0;
}
```

`running` and `paused` announcements are published whenever `sc_get_status()` changes to either, but `wait_for_phase_quorum` is never called for them — consistent with section 8.4 guidance that these two are observed, not gated, in this binding.

---

## 17. Adapter implementation

This implementation binds the edge transaction schema onto TLM-2.0's loosely-timed (LT) style: `tlm_generic_payload` as the in-process envelope, a blocking call with a timing-annotated `sc_time& delay`, and `delay` feeding the `DistributedQuantumKeeper` directly (see chapter 15). Most edges are pure signal propagation: a write needs no reply at all and can be fire-and-forget. Only a read needs to block — and even then, only the one calling process, not the simulation kernel, as shown in Example 16:

*Example 16. The egress adapter's `b_transport` implementation, binding the transaction schema onto TLM-2.0 LT.*

```cpp
void EgressAdapter::b_transport(tlm_generic_payload& trans, sc_time& delay) {
  auto txn_id = next_txn_id();
  publish_transaction(trans, txn_id);    // async publish, never blocks the OS thread
  delay = quantum_for(edge_id_);         // feeds the quantum keeper

  if (trans.get_command() == tlm::TLM_WRITE_COMMAND) {
    trans.set_response_status(tlm::TLM_OK_RESPONSE);
    return;                              // fire-and-forget — no wait() needed
  }

  // TLM_READ_COMMAND: must return data, so wait for the response
  pending_[txn_id] = sc_event();
  wait(pending_[txn_id]);                // suspends this process only, not the simulation kernel
  apply_response_to_payload(trans, txn_id);
}

// transport subscriber callback (I/O thread), on receiving a response message
pending_[sample_txn_id].async_notify();  // thread-safe wake, per see chapter 15
```

A per-type codec, written once per data type rather than once per edge, and a per-edge binding table mapping `edge_id` to local port-application logic, translate the standardized schema into local SystemC types. The codec keys here (`"uint16"`, `"bool"`) are exactly the canonical `transaction-data-type` values from section 7.3 — this map is the SystemC-side realization of that registry, one entry per canonical type this implementation actually needs to support. `transaction_data` is a `std::variant` whose alternatives correspond exactly to CDDL's `transaction-data` choice (see 7.3) — `bool` / `int8`…`uint64` / `float32`/`float64` / `bstr` map directly onto `bool`, `int8_t`…`uint64_t`, `float`/`double`, and `std::vector<uint8_t>` — so a codec's signature is traceable to the standardized registry rather than holding a generic, untyped value, shown in Example 17:

*Example 17. The `transaction_data` variant and `PortCodec` registry translating wire values into local SystemC port types.*

```cpp
using transaction_data = std::variant<bool, int8_t, int16_t, int32_t, int64_t,
                                uint8_t, uint16_t, uint32_t, uint64_t,
                                float, double, std::vector<uint8_t>>;

struct PortCodec {
  std::function<transaction_data(sc_module*, const std::string&)> read;
  std::function<void(sc_module*, const std::string&, const transaction_data&)> write;
};
std::map<std::string, PortCodec> codecs = {
  {"uint16", { read_sc_uint16_port, write_sc_uint16_port }},
  {"bool",   { read_sc_bool_port,   write_sc_bool_port } },
};
```

**Known limitations of this binding:**

- **No pipelining.** This binding serializes per call site — a process can't issue transaction 2 before transaction 1 returns. Edges that tolerate the time-bound via `quantum` are unaffected; edges that genuinely need multiple outstanding in-flight transactions would need a different binding, which this implementation does not currently define.
- **Fan-out.** Partitions with many boundary edges per partition pair should use index-based multiplexing (e.g. `tlm_utils::multi_passthrough_initiator_socket`/`target_socket`) rather than one adapter instance per edge.

---

## 18. Telemetry

Telemetry uses best-effort/low-priority delivery in this implementation, kept on a separate channel from the correctness-critical time advancement policy (see chapter 15), so a noisy monitoring subscriber can never compete for bandwidth or priority with simulation-correctness traffic.

Peer and backend counts are derived from Zenoh liveliness tokens (one per backend per run) rather than self-reported by any backend — any observer, including a dashboard unrelated to the authoring UI, can compute the same count independently by subscribing to the same presence pattern.

### 18.1 Rendering telemetry in the simulation view

A `telemetry` message is keyed per `server_id` (chapter 9), not per topology node — several nodes can share one server. Svelte Flow already tracks, per node, which server it resolved to (the `resolvedPartition` field shown in Example 1), so the natural place to land an incoming sample is directly on the matching node's own `data`, using Svelte Flow's own update path rather than a separate store the graph knows nothing about.

Example 18 shows this: a subscription module that, on each incoming sample, finds every node currently resolved to that `server_id` and calls Svelte Flow's `updateNodeData` on it directly; and a custom node component, registered the normal Svelte Flow way via `nodeTypes`, that renders whatever lands in its own `data.telemetry`. (Exact `zenoh-ts` method and property names should be checked against the API current at implementation time; the shape of the subscription — one callback-based subscriber per run, keyed by a wildcard `telemetry/**`, payload decoded as UTF-8 JSON — is what this example is illustrating.)

*Example 18. Subscribing to telemetry over `zenoh-ts` and pushing it into the matching node's data via Svelte Flow's own update path.*

```ts
// telemetry.ts — one subscription per run
import { Session, KeyExpr } from "@eclipse-zenoh/zenoh-ts";
import type { Node } from "@xyflow/svelte";

export async function subscribeTelemetry(
  session: Session,
  runId: string,
  getNodes: () => Node[],
  updateNodeData: (id: string, data: Record<string, unknown>) => void,
) {
  const keyExpr = new KeyExpr(`fss/v1/${runId}/telemetry/**`);
  await session.declareSubscriber(keyExpr, (sample) => {
    const msg = JSON.parse(new TextDecoder().decode(sample.payload));
    for (const node of getNodes()) {
      if (node.data.resolvedPartition === msg.server_id) {
        updateNodeData(node.id, {
          telemetry: { run_state: msg.run_state, sim_time_sec: msg.sim_time_sec },
        });
      }
    }
  });
}
```

```svelte
<!-- App.svelte — wiring the subscription to the graph through useSvelteFlow() -->
<script lang="ts">
  import { SvelteFlow, useSvelteFlow, type Node } from "@xyflow/svelte";
  import SimNode from "./SimNode.svelte";
  import { subscribeTelemetry } from "./telemetry";

  let nodes = $state.raw<Node[]>(initialNodes);
  const { updateNodeData } = useSvelteFlow();
  const nodeTypes = { simNode: SimNode };

  subscribeTelemetry(session, runId, () => nodes, updateNodeData);
</script>

<SvelteFlow bind:nodes {nodeTypes} fitView />
```

```svelte
<!-- SimNode.svelte — a custom node, registered via nodeTypes, reading its own data -->
<script lang="ts">
  import type { NodeProps } from "@xyflow/svelte";
  let { data }: NodeProps = $props();
</script>

{#if data.telemetry}
  <span class="badge {data.telemetry.run_state}">
    {data.telemetry.run_state} · t={data.telemetry.sim_time_sec.toFixed(3)}s
  </span>
{/if}
```

Nothing here is standardized — the `telemetry` field's shape inside `data`, the badge, and the lookup by resolved partition are all implementation choices. What is fixed is only what the subscriber receives: a conformant `telemetry` message, decodable the same way regardless of which simulation view subscribes to it.

---

## 19. Implementation roadmap

Each standardized artifact should, by the end of its phase, be specified independently of this implementation's specific choices, with a worked example showing at least one alternative binding (e.g., the same `transaction` message carried over MQTT instead of Zenoh) to validate that the schema itself, not the binding, is what makes it usable.

Table 17 lays out a phased path from a first draft of each schema to a fully conformant, tested implementation.

*Table 17. The phased implementation roadmap, mapping standardized artifacts to implementation work.*

| Phase | Scope | Work Product | Implementation work |
|---|---|---|---|
| 1 | Single backend, one-way telemetry | `telemetry` (draft) | Zenoh wiring; Svelte Flow UI renders live telemetry info |
| 2 | User-authored graph, single backend | `topology` (draft) | Factory-based graph builder; SystemC elaboration/run cycle |
| 3 | Multi-node, static top-down partitioning | `topology.partition` field finalized; `phase` (draft) | Per-partition subgraph split; boundary-edge identification; cross-node elaboration/start_of_simulation rendezvous |
| 4 | Dynamic, capability-driven partitioning | `capability`, `assignment` | Configuration authority; liveliness-based capability propagation |
| 5 | Coordinated run control | `control`; `phase` finalized | Start/pause/resume/stop requests resolved across nodes via phase quorum; SystemC phase callbacks wired to `start_of_simulation`/`end_of_simulation` gates |
| 6 | Distributed time synchronization | `time`, `quantum` semantics | Lock-step algorithm; `DistributedQuantumKeeper`; SystemC `async_notify()` usage |
| 7 | Edge transaction routing | `transaction` | LT-style `b_transport` bridges; codec/edge-binding registries |
| 8 | Telemetry and monitoring | `telemetry` finalized | Heartbeats; presence-derived counts |
| 9 | Hardening | Regression test suite | CI/CD flow; test / API coverage |

---

## 20. Open issues / Discussion topics

- **Re-elaboration cost.** SystemC's structural build phase means any topology change requires a full backend restart for the affected partition — a real friction point for interactive editing workflows (see chapter 13), specific to this simulation kernel choice rather than to the topology schema itself.
- **Delivery-ordering enforcement.** This implementation relies on a single backend's `transaction` and `time` messages being delivered to any given peer in publish order (see chapter 15). That holds for a per-publisher reliable Zenoh session; a future transport binding that load-balances messages across multiple paths, or otherwise doesn't preserve per-sender ordering, would need an explicit flush/acknowledgment step added before publishing a `time` advancement announcement.

---

# Appendices

*All appendices, including the glossary (Appendix C), are gathered here at the end of the document, after both Part A and Part B, regardless of which part they illustrate.*

---

## Appendix A — Standardized schema catalog

Table 18 lists every standardized CDDL rule name in this document in one place.

*Table 18. The catalog of standardized CDDL schema names, their purpose, and where each is defined.*

| Schema (CDDL rule name) | Purpose | Defined in |
|---|---|---|
| `topology` | Deployed graph: nodes, edges, params, placement overrides | chapter 3 |
| `capability` | Hostable types, load, and priority advertised by a simulation node | see chapter 4 |
| `assignment` | Resolved placement of a graph node onto a simulation node | chapter 5 |
| `time` | Next-scheduled-synchronization-time announcement | chapter 6 |
| `transaction` | Edge transaction envelope | chapter 7 |
| `phase` | Milestone readiness announcement | chapter 8 |
| `control` | Request to start, pause, resume, or stop a run | chapter 9 |
| `telemetry` | Run state reported by each simulation node | chapter 10 |

This catalog is the concrete artifact proposed for contribution to the Federated Simulation Standard. Each schema is intended to be implementable independently of any particular reference implementation.

The same eight schemas, combined into one self-contained CDDL specification, are reproduced below exactly as they appear across (see chapter 3 through 10) — this is the actual machine-processable artifact: it can be fed directly to a CDDL validator (e.g. the `cddl` reference tool) to check a candidate message against the standard, rather than read as documentation alone. This consolidated specification is given in API definition 10.

*API definition 10. The complete, consolidated CDDL specification combining all eight schemas.*

```cddl
; --- Top-level messages ---

topology = {
  graph_id: tstr,
  run_id: tstr,
  version: uint,
  nodes: [* topology-node],
  edges: [* topology-edge],
}

capability = {
  server_id: tstr,
  node_types: [* tstr],
  load: float64,
  priority: uint,
}

assignment = {
  node_id: tstr,
  server_id: tstr / null,
  resolution: "explicit" / "auto" / "unresolved",
}

time = {
  run_id: tstr,
  server_id: tstr,
  next_sync_time_sec: float64,
}

transaction = {
  edge_id: tstr,
  txn_id: tstr,
  command: "WRITE" / "READ",
  delay_sec: float64,
  address: uint,
  data_type: transaction-data-type,
  data: transaction-data,
  ? ext: { * tstr => any },
}

phase = {
  run_id: tstr,
  server_id: tstr,
  phase: lifecycle-phase,
  ready: bool,
}

control = {
  run_id: tstr,
  request_id: tstr,
  command: "start" / "pause" / "resume" / "stop",
}

telemetry = {
  run_id: tstr,
  server_id: tstr,
  run_state: "initializing" / "running" / "paused" / "stopped" / "error",
  sim_time_sec: float64,
  quantum_sec: float64,
  next_sync_time_sec: float64,
  local_node_count: uint,
  active_edge_count: uint,
  wall_clock_ts: uint,
}

; --- Supporting rules ---

$lifecycle-phase /= "elaboration" / "before_end_of_elaboration" / "end_of_elaboration"
                   / "start_of_simulation" / "running" / "paused"
                   / "end_of_simulation" / "stopped"

topology-node = {
  id: tstr,
  type: tstr,
  partition: tstr / null,
  params: { * tstr => any },
}

topology-edge = {
  id: tstr,
  source: tstr,
  sourceHandle: tstr,
  target: tstr,
  targetHandle: tstr,
  quantum: float64,
}

; Canonical transaction data_type values and the shape `data` takes for each (see 7.3).
transaction-data-type = "bool" / "int8" / "int16" / "int32" / "int64"
                / "uint8" / "uint16" / "uint32" / "uint64"
                / "float32" / "float64" / "bytes"

int8   = -128..127
int16  = -32768..32767
int32  = -2147483648..2147483647
int64  = -9223372036854775808..9223372036854775807
uint8  = 0..255
uint16 = 0..65535
uint32 = 0..4294967295
uint64 = 0..18446744073709551615

transaction-data = bool / int8 / int16 / int32 / int64
          / uint8 / uint16 / uint32 / uint64
          / float32 / float64 / bstr
```

---

## Appendix B — Key-expression reference (informative)

Each line below is a Zenoh key expression — the topic-like address a message is published or subscribed to under, in this reference implementation's binding (see chapter 14). They are listed here purely as a quick lookup table; the list itself is not part of the standard, only the schemas it routes are.

A key expression is what actually *distributes* the standardized schema content across the pub/sub network: a simulation node or simulation view receives only the messages it subscribes to, and — since no message carries a category discriminator in its own payload (see chapter 3) — the key it arrived on is the only thing telling a subscriber which of the eight schemas to validate it against. `<run_id>`, `<server_id>`, `<node_id>`, `<node_type>`, and `<edge_id>` are placeholders, substituted with the actual identifier for a given run, node, or edge; every concrete message therefore has its own concrete key, not just a key per category. `fss/v1/` is this binding's fixed namespace root and version number, and `<run_id>` scopes every key to one specific deployed run — see chapter 14 for the full explanation of both. The complete list is given in Example 19.

*Example 19. The complete list of Zenoh key expressions used by this reference implementation.*

```
fss/v1/<run_id>/topology
fss/v1/<run_id>/capability/<server_id>/<node_type>
fss/v1/<run_id>/assignment/<node_id>
fss/v1/<run_id>/transaction/<edge_id>
fss/v1/<run_id>/control
fss/v1/<run_id>/time/<server_id>
fss/v1/<run_id>/phase/<server_id>
fss/v1/<run_id>/telemetry/<server_id>
fss/v1/<run_id>/validate
fss/v1/<run_id>/liveliness/<server_id>
fss/v1/<run_id>/bid/<node_id>
```

---

## Appendix C — Glossary of terms and terminology

This glossary covers terminology introduced or given a specific meaning by this document. Where the term used elsewhere in this document is a specific wire field, CDDL rule, or code identifier, the glossary entry gives it a natural-language name here and names the actual identifier within the meaning. The full list is given in Table 19.

*Table 19. The complete glossary of terms used throughout this document, in alphabetical order.*

| Term | Meaning |
|---|---|
| **Adapter** | The component that translates one edge's data between the standardized transaction schema on the message bus and a simulation node's own local representation: an egress half on the partition hosting the source node, an ingress half on the partition hosting the target. What varies per edge is only the data type and local binding; the envelope it exchanges is standardized (see 7.1). |
| **Assignment Policy** | Schema describing a resolved placement of a graph node onto a simulation node; the CDDL rule is named `assignment` (see 5.2). |
| **Asynchronous Notification** | The IEEE 1666 mechanism for waking a SystemC process from outside the simulation kernel thread; required wherever a transport callback thread needs to hand off to a kernel-thread process. The method is named `async_notify()` (see chapters 15, 16).  |
| **Binding** | An implementation's mapping of an abstract policy onto a concrete transport, encoding, or simulation kernel API. Always implementation-specific, never standardized (see 2.1). |
| **Blocking Transport Call** | The TLM-2.0 LT blocking call used to carry a edge transaction within a process in this binding. The call is named `b_transport` (see chapter 17). |
| **Capability Policy** | Schema describing what node types, load, and priority a simulation node advertises as hostable; the CDDL rule is named `capability` (see chapter 4). |
| **Client-Server Architecture** | The pattern this reference implementation applies to realize the simulation view and simulation node roles: the simulation view as client (frontend), the simulation node as server (backend) (see chapter 12). Not part of the standard — Part A defines the two roles independently of any particular architectural pattern (see 2.5). |
| **Codec / Edge-Binding Registry** | This implementation's per-type and per-edge lookup tables translating `transaction` wire fields into local SystemC port reads/writes (see chapter 17). |
| **Configuration Authority** | Whatever mechanism — dedicated service, elected leader, or decentralized bidding protocol — computes and publishes assignments; also called the resolution authority (see 2.6). |
| **Conformant (implementation)** | An implementation that correctly produces and/or consumes the standardized schemas (see 2.2 and Appendix A), regardless of which transport, simulation kernel, or user interface it uses. |
| **Control Policy** | Schema for a request to start, pause, resume, or stop a federated simulation; the CDDL rule is named `control` (see 9.2). Authored as intent — never itself evidence that a transition occurred, which remains the role of the **Phase Policy**. |
| **Data Type Registry** | The standardized set of canonical `data_type` values (`bool`, `int8`…`uint64`, `float32`/`float64`, `bytes`) and the exact shape `data` takes for each, so any two conformant implementations agree on scalar payloads without private coordination. The CDDL socket type is named `transaction-data-type` (see 7.3). |
| **Decision** | What will actually happen. Computed by a configuration authority from intent and capability, published as an assignment (see 2.7). |
| **Delivery-Ordering Guarantee** | The requirement that a simulation node's `time` advancement announcement for time T reach a peer no earlier than every `transaction` message that node published with an effective time at or before T. This — not a wall-clock latency margin — is what makes the time policy safe to use (see 6.2, 7.4). |
| **Edge Transaction Policy** | Schema for an edge transaction envelope exchanged between two simulation nodes; the CDDL rule is named `transaction` (see 7.2). |
| **Egress / Ingress** | The two halves of an adapter (see 7.1) in this implementation — one publishing on the source partition, one subscribing on the target partition (see chapter 17). |
| **Elaboration** | SystemC's structural build phase, completed before `sc_start()`; the module hierarchy is fixed once this phase ends, which is why a topology change requires a backend restart in this implementation (see chapter 17). |
| **Federated Simulation Standard** | The initiative this document proposes a candidate contribution to: a standardized API for exchanging topology, capability, assignment, edge transaction, and telemetry information across independently developed simulation nodes. |
| **Generic Payload** | TLM-2.0's in-process transaction envelope, serialized to and from the `transaction` wire schema by this binding. The type is named `tlm_generic_payload` (see chapter 17). |
| **Graph ID** | The identifier for a model's own stable identity — the graph/topology itself, independent of how many times it's been run. Unlike `run_id`, this does *not* change on a rerun; it changes only when the model itself is redeployed with edits, tracked by `version`. The field is named `graph_id`, carried only by the topology policy (see 3.2). |
| **Intent** | What the user wants. Authored by the simulation view and published once per deploy as a topology message (see 2.7). |
| **Liveliness Token** | A Zenoh primitive used to track presence; automatically withdrawn if the declaring process disconnects, used here for capability and presence propagation for backends (see chapter 14). |
| **Lookahead Window** | The bounded look-ahead window a backend may simulate before checking in — what the rest of this document calls the quantum. `DistributedQuantumKeeper` is this implementation's class backing that window with the time advancement policy instead of a local simulation kernel (see chapter 15). |
| **LT (Loosely-Timed)** | The TLM-2.0 coding style used by this binding; calls block the calling process only, via cooperative yield, not the simulation kernel or partition as a whole (see chapter 15). |
| **Message Bus** | The medium that transports the policies: every simulation node and simulation view connects to it, so publishers and subscribers can exchange information regardless of which binding realizes it (see 2.4). |
| **Next Synchronization Time** | A simulation node's announced next point at which it might affect a peer, used by the time policy regardless of the simulation paradigm. The field is named `next_sync_time_sec` (see 6.2). |
| **Orchestration** | Centralized control over placement, timing, or routing decisions in a distributed system — one component deciding what the others should do. A simulation view taking on this role is not merely discouraged but non-conformant: this architecture requires that no component play it (see 2.7). |
| **Partition** | One simulation node's portion of the overall deployed graph. |
| **Phase Policy** | Schema for a simulation node's milestone announcement, used to coordinate construction and teardown; the CDDL rule is named `phase` (see 8.2). The outcome/observation counterpart to a **Control Policy** request. |
| **Policy** | One of the eight standardized concerns this document defines — Topology, Capability, Assignment, Time, Edge Transaction, Control, Phase, Telemetry. The conceptual contract (what it means, who produces/consumes it, when it's used), as distinct from its concrete CDDL **Schema**. Used as the umbrella term for "what Part A standardizes" (see 2.2, and chapter 3). |
| **Quantum** | The minimum simulated-time lookahead bound a topology policy mandates on a given edge, used by the synchronization algorithm to decide how far a node may advance — not a wall-clock network-latency margin. The field is named `quantum` (see 3.2, 6.2). |
| **Remote-API Bridge** | A standalone Zenoh router binary, statically linked with the remote-api plugin, exposing a WebSocket endpoint so browser clients can connect without a custom relay server. The binary is named `zenoh-bridge-remote-api` (see chapter 14). |
| **Resolution Status** | The state of a node's placement: `explicit` (user-specified), `auto` (computed), or `unresolved` (no match found) (see chapter 5). |
| **Run ID** | The identifier shared by every message belonging to one execution of a deployed graph — fresh on every rerun, even if the graph itself (`graph_id`) is unchanged. Every one of the eight schemas carries it as `run_id`, and this reference implementation scopes every Zenoh key under it (see 3.2, and chapter 12). |
| **Schema** | The concrete CDDL type definition for one **Policy** — the actual structure (field names, types, choices) that a conformant message must match. Reserved specifically for the CDDL artifact itself; the broader standardized concern it implements is the policy (see 2.1). |
| **Simulation Node** | A simulation engine owning one partition of the deployed graph; builds, executes, and reports on its assigned subgraph; never renders a UI (see 2.5). Part B, chapter 12 proposes a reference implementation — a client-server architecture in which this role is the server. |
| **Simulation View** | The view onto the composed system. Authors intent and renders whatever the message bus carries back; never executes simulation logic or decides placement (see 2.5). Part B, chapter 12 proposes a reference implementation one implementation — a client-server architecture in which this role is the client. |
| **SystemC** | The discrete-event simulation kernel used as a reference backend in this implementation. |
| **Telemetry** | What is currently happening. Published continuously by simulation nodes for any number of independent, purely observational subscribers (see 2.7, and chapter 10). |
| **Telemetry Policy** | Schema for a simulation node's self-reported run state; the CDDL rule is named `telemetry` (see 10.1). |
| **Time Advancement Policy** | Schema for a simulation node's announcement of its next possible point used for synchronization; the CDDL rule is named `time` (see 6.2). |
| **TLM-2.0** | Transaction-Level Modeling, the SystemC standard used to bind the edge transaction schema onto local C++ types (see chapters 15). |
| **Topology Policy** | Schema describing the structure of a distributed system, defined as a deployable graph: nodes, edges, parameters, and placement overrides; the CDDL rule is named `topology` (see chapter 3). |
| **Transaction Identifier** | The correlation identifier matching a `READ` command in an edge transaction to its eventual response. The field is named `txn_id` (see 7.2). |
| **Zenoh** | The pub/sub (and query) transport chosen for this reference implementation (see chapters 12, 14).|

---

## Appendix D — References to other standards and technologies

This document draws on, or its reference implementation chooses, the following external standards and technologies. None of them are part of what this document standardizes; they're listed here for traceability.

[1] Concise Binary Object Representation (CBOR), RFC 8949, <https://cbor.io/> <br>
[2] Concise Data Definition Language (CDDL), RFC 8610, <https://www.rfc-editor.org/rfc/rfc8610> <br>
[3] High Level Architecture (HLA), IEEE 1516-2025, <https://standards.ieee.org/ieee/1516/6687/> <br>
[4] Svelte Flow, <https://svelteflow.dev/> <br>
[5] SystemC, IEEE 1666-2023, <https://ieeexplore.ieee.org/document/10246125> <br>
[6] Zenoh, <https://zenoh.io/> <br>

---
