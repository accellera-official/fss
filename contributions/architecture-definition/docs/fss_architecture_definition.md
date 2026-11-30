# Accellera Federated Simulation Standard (FSS) — Architecture Definition Document

### Proposal for a Standardized Messaging Scheme and Data Model for Distributed, Multi-Node Simulation

**Version 1 — Draft**

**Date:** July 2026

Author: Martin Barnasconi, Accellera FSS Working Group Chair

© 2026 Accellera Systems Initiative

*Assisted-by: Claude Sonnet 4.6 & 5*

---

## Table of contents

[Introduction](#introduction)

**[Part A — Architecture and messaging schemes](#part-a--architecture-and-messaging-schemes)**

1. [Motivation & problem statement](#1-motivation--problem-statement)
2. [Standardization concepts](#2-standardization-concepts)
3. [Message envelope](#3-message-envelope)
4. [Topology policy](#4-topology-policy)
5. [Capability policy](#5-capability-policy)
6. [Assignment policy](#6-assignment-policy)
7. [Time advancement policy](#7-time-advancement-policy)
8. [Edge transaction policy](#8-edge-transaction-policy)
9. [Phasing policy](#9-phasing-policy)
10. [Control policy](#10-control-policy)
11. [Telemetry policy](#11-telemetry-policy)
12. [Open issues / Discussion topics](#12-open-issues--discussion-topics)

**[Part B — Proof-of-Concept definition](#part-b--proof-of-concept)**

13. [Proof-of-concept overview](#13-proof-of-concept-overview)
14. [Message encoding and policy examples](#14-message-encoding-and-policy-examples)
15. [Transport and configuration](#15-transport-and-configuration)
16. [Time synchronization and advancement](#16-time-synchronization-and-advancement)
17. [Phasing announcements](#17-phasing-announcements)
18. [Telemetry user interface](#18-telemetry-user-interface)
19. [Implementation roadmap](#19-implementation-roadmap)
20. [Open issues / Discussion topics](#20-open-issues--discussion-topics)

**Appendices**

- [Appendix A — Standardized schema catalog](#appendix-a--standardized-schema-catalog)
- [Appendix B — Glossary of abbreviations, acronyms, terms and terminology](#appendix-b--glossary-of-abbreviations-acronyms-terms-and-terminology)
- [Appendix C — Interoperability study: FSS and FMI3 (informative)](#appendix-c--interoperability-study-fss-and-fmi3-informative)
- [Appendix D — Interoperability study: FSS and DCP (informative)](#appendix-d--interoperability-study-fss-and-dcp-informative)
- [Appendix E — Interoperability study: FSS and SMP2 (informative)](#appendix-e--interoperability-study-fss-and-smp2-informative)
- [Appendix F — Interoperability study: FSS and ED247/VISTAS (informative)](#appendix-f--interoperability-study-fss-and-ed247vistas-informative)
- [Appendix G — Interoperability study: FSS and HLA (informative)](#appendix-g--interoperability-study-fss-and-hla-informative)
- [Appendix H — Interoperability study: FSS and SystemC (informative)](#appendix-h--interoperability-study-fss-and-systemc-informative)
- [Appendix I — References (informative)](#appendix-i--references-informative)

---

## Introduction

This document proposes a standardized messaging scheme and data model for distributed, multi-node simulation, intended as a candidate contribution to the **Federated Simulation Standard (FSS)**. With standardized schemas and underlying data model, connecting two or more independent simulation engines becomes a matter of implementing the same known contract, rather than writing custom integration code specifically for each simulation engine.

The document is split into two parts that are intentionally kept apart: **Part A** proposes the foundation of the Federated Simulation Standard, describing *what* to exchange — the policies, their schemas, field semantics, and the architectural principles any conformant implementation is expected to comply with. **Part B** defines a proof-of-concept, with the aim of validating that the Schema definitions from Part A are sufficient and practical.

In addition, this document includes an initial assessment of existing simulation standards and technologies, to compare their capabilities with those proposed by FSS, and to identify areas of alignment, interoperability opportunities, and gaps. These assessments are included as informative appendices.

---

# Part A — Architecture and messaging schemes

*Everything in this part describes what can be exchanged between one or more simulation nodes: message envelope, policies, field semantics, and the architectural principles a conformant implementation should follow. No transport, simulation engine, or user-interface technology is named here; those choices are implementation-defined and belong to Part B.*

---

## 1. Motivation & problem statement

Federating a simulation — composing multiple independently-built simulation engines into one distributed run — raises four fundamental questions and concerns that any standard in this space has to answer, regardless of which technologies happen to implement it.

### 1.1 Composition

**How is the composition of different models and simulation engines, acting together as one distributed system simulation, actually defined?**

Before anything can run, there has to be a way to describe which simulation engines exist, how they connect to each other, and which engine is responsible for which part: a model of the deployed system as *intent*, not something fixed only at integration time by whoever happens to be assembling it.

### 1.2 Interoperability

**Once composed, how do independently-built simulation engines actually interoperate — exchange data, agree on simulation time, align on phasing together — without every new pairing of engines reinventing its own semantics?**

Interoperability between simulation engines built by different organizations, in different languages, using different simulation technology, is precisely the problem a standard aims to solve. Interoperability should result in an agreed messaging scheme, a sound definition of the execution semantics, and a formalization of the underlying data model to capture and distribute the intent.

### 1.3 Observability

**Once a distributed simulation is composed and running, how do we keep visibility into the whole distributed system, not just inside a single engine?**

This requires a mechanism to view and inspect the system status at the global level, which in turn requires the various simulation engines to share information on their actual status and state.

### 1.4 Extendability and adaptability

**Given that existing standards and technologies already address parts of this problem, how should a new standard position itself relative to them?**

This standard does not aim to replace any existing standard or technology in this domain; it aims to facilitate the integration of these existing standards and technologies into one federated simulation. As the set of standards and technologies to bridge is neither fixed nor complete, extendability and adaptability should be faciliated by the messaging scheme and data model, while preserving the notion of having an agreed defintion on what type of information is exchanged.  

These four concerns are addressed by introducing the concept of *policies*: a set of schemas defining the data model and semantics such that simulation engines can talk to each other. These policies are not bound to a specific simulation engine, transport, or authoring tool. That independence is fundamental: by having standardized policies, an implementor is able to develop adapters to implement the standard for existing or new simulation engines, rather than designing a new protocol from scratch for every simulation pairing. This is the explicit goal of the Federated Simulation Standard, and the standardization concepts and architectural choices proposed in this document are evaluated against this goal.

---

## 2. Standardization concepts

### 2.1 The governing principle

The Federated Simulation Standard should define *what to exchange*: policies, type definitions, and semantics. It should not define *how it is exchanged*: transport protocol, wire encoding, addressing scheme, simulation engine, language bindings, or the internal algorithm a simulation kernel uses to arrive at a decision. As long as two or more implementations exchange messages following the same rules, they should be able to interoperate, even if each runs an entirely different simulation engine over an entirely different transport, bridged by a gateway that simply forwards conformant payloads.

### 2.2 Areas requiring standardization

Composing independently-built simulation engines into one distributed simulation touches on several distinct concerns, each of which needs its own standardized contract. The following areas have been identified for standardization:

- **Topology**: the structure of the distributed simulation itself: what simulation nodes and edges between these nodes exist, their parameters, and any explicit instance overrides.
- **Capability**: what a simulation engine is able to host, so that a node's instance can be resolved.
- **Assignment**: the resolved outcome of that instance assignment.
- **Time advancement**: a simulation engine's next synchronization time-point announcement, needed to keep simulated time advancing safely across simulation nodes.
- **Edge transaction**: the envelope carrying a signal or transaction from one simulation node to another.
- **Phasing**: a simulation engine's milestone announcement, needed to coordinate construction and teardown across simulation nodes.
- **Control**: a request to start, pause, resume, or stop a run, needed so a federated simulation can be operated in a standardized way regardless of how orchestration is handled.
- **Telemetry**: a simulation engine's self-reported run state, for observability.

In the following sections these areas are further explained and detailed.

### 2.3 Adapter design pattern

Every simulation engine has its own internal API, data model, and execution semantics. Different engines rarely share any of this by coincidence, and there is no commonly agreed strategy or standard for bridging the differences. In this proposal, bridging that gap is the job of an *adapter*: an integration concept an implementer builds once, rather than reinventing a handshake for every other engine it might ever need to interoperate with. Concretely, an implementer of a simulation node targeting the Federated Simulation Standard needs to build:

1. Ingestion of the topology, representing the distributed nature of the simulation.
2. Emission of the capability of each simulation node participating in the simulation.
3. Ingestion of the assignment of a participant to a simulation node in the topology.
4. Bidirectional handling of the simulation synchronization and time advancement.
5. Bidirectional handling of the actual signal or data transfer captured in a transaction.
6. Emission and ingestion of the simulation phasing.
7. Emission and ingestion of the control interface.
8. Emission of telemetry information of each participant.

None of this requires adopting any particular transport, simulation kernel, or user interface, which are considered implementation-defined.

### 2.4 Transport- and protocol-agnostic message bus

Every adapter built still needs *some* medium to actually carry a published message to whoever is subscribed to it, but the standard does not aim to impose any particular one. This document calls that medium the *message bus*: a generic term for wherever conformant messages are actually published and observed, regardless of what protocol, network topology, or piece of software realizes it underneath. To carry different predefined message types in a transport-agnostic way, every message uses a standardized envelope structure.

### 2.5 Simulation view and simulation node roles

This architecture separates two roles, each with a unique responsibility:

- **Simulation view**: The view onto the whole federated system: authors the system intent (i.e., topology) and renders whatever capability, assignment, transaction, and telemetry info the message bus carries back.
- **Simulation node**: One subgraph of the deployed graph: builds and executes its assigned nodes and edges, advertises capability, and publishes the info that flows back to any simulation view.

The split in roles is deliberate: a simulation view is where the federate system could be viewed as a whole; the simulation node, or distribution of simulation nodes, is where things are actually simulated. There could be multiple simulation views, such as a desktop app, a mobile dashboard, an independent monitoring tool; they can observe the same distributed simulation at once, each reconstructing its own view independently. Note that the simulation view is not targeting to replace a (graphical) user interface of a simulation engine. The simulation view introduced here is only a means to look at the constellation of the federated simulation.

A simulation node represents a simulation engine, owning a disjoint slice of the deployed graph. A topology node may itself be composite; hosting a nested topology, with its own nodes and edges. A simulation view observing a composite node's nested graph is doing nothing different from observing a top-level one: same message bus, same schemas. Composing nested views back into the global one covering the whole system is a matter of subscribing to the right keys, not a separate mechanism, though doing so across multiple message busses simultaneously is implementation-defined.

### 2.6 Configuration authority

Several of the areas identified in section 2.2 require matching what's requested against what's available to satisfy it, for example resolving which simulation node should host a given part of the deployed topology. This resolution is performed by a *Configuration authority*, not a third architectural role alongside the simulation view and simulation nodes (see 2.5), but a function performed by one or more simulation nodes themselves.

The standard deliberately does not define this entity explicitly: it specifies only that a conformant resolution must eventually appear, leaving which mechanism produces it entirely to an implementation. That could be a dedicated stateless configuration service, an elected simulation node leader, or a decentralized bidding protocol over per-node queries; all three are equally conformant choices. Part B will apply one of these approaches.

### 2.7 Orchestration and central control

Orchestration — deciding instance assignment, timing, or routing across simulation nodes, etc. — is considered implementation-defined. The standard does not prescribe which component, if any, plays this role: an implementation may assign it to a dedicated service, to an elected simulation node, to the simulation view, or distribute it among the simulation nodes themselves.

What the standard does define is the *outcome* of any such orchestration: an assignment message must eventually appear, published to the message bus, regardless of which mechanism produced it (see 2.6). How that outcome is reached is entirely up to an implementation. This means the proposeed standard does not impose the need for a central controller, but an implementation may have or use one.

### 2.8 Taxonomy: policy overview

Sections 2.2 and 2.3 identified eight areas needing a standardized contract; this section defines each as a *policy* and maps it onto the entities defined in section 2.5: which of the simulation view or the simulation nodes produces it, and which consumes it.

*Table 1. The eight standardized policies: who produces, who consumes, and how often.*

| Policy | Produced by | Consumed by | Frequency |
|---|---|---|---|
| Topology | Simulation View | Configuration authority, Simulation nodes | Once per deploy |
| Capability | Simulation nodes | Configuration authority, Simulation views | On change (sparse) |
| Assignment | Configuration authority | Simulation nodes, Simulation views | Once per resolution |
| Time advancement | Simulation nodes | Simulation nodes | Per synchronization interval |
| Edge transaction | Simulation nodes | Simulation nodes | Per simulation event |
| Phasing | Simulation nodes | Simulation nodes | Per phase/milestone |
| Control | Simulation View, Simulation nodes | Simulation nodes | As needed |
| Telemetry | Simulation nodes | Simulation View or any other subscriber | As needed |

Each policy's concrete schema is defined in chapters 4 to 11.

---

## 3. Message envelope

### 3.1 Introduction

Every message exchanged on the message bus uses a standardized envelope. This envelope makes the policy type and its Quality of Service requirement(s) explicit, independent of whatever addressing or channel the transport uses.

### 3.2 Message envelope definition

*Schema definition 1. The message envelope schema in CDDL.*

```cddl
message = {
  policy: $policy-type,
  ? qos: qos,
  payload: any,
}

qos = {
  ? priority:           $priority-type      .default "fss/qos/priority/data",
  ? reliability:        $reliability-type   .default "fss/qos/reliability/best-effort",
  ? congestion-control: $congestion-control-type .default "fss/qos/congestion/drop",
}

$policy-type /= "fss/policy/topology/v1"    /
                "fss/policy/capability/v1"  /
                "fss/policy/assignment/v1"  /
                "fss/policy/time/v1"        /
                "fss/policy/transaction/v1" /
                "fss/policy/control/v1"     /
                "fss/policy/phase/v1"       /
                "fss/policy/telemetry/v1"

$priority-type /= "fss/qos/priority/realtime"         /
                  "fss/qos/priority/interactive-high" /
                  "fss/qos/priority/interactive-low"  /
                  "fss/qos/priority/data-high"        /
                  "fss/qos/priority/data"             /
                  "fss/qos/priority/data-low"         /
                  "fss/qos/priority/background"

$reliability-type /= "fss/qos/reliability/best-effort" /
                     "fss/qos/reliability/reliable"

$congestion-control-type /= "fss/qos/congestion/drop" /
                            "fss/qos/congestion/block"
```

Table 2 gives the field-level meaning of each.

*Table 2. Field definitions of the message envelope schema.*

| Field | Type | Meaning |
|---|---|---|
| `policy` | `$policy-type` | Identifies which policy this message carries and, via the `/v1` version segment, which schema version its `payload` conforms to. |
| `qos` | `qos` (optional) | The Quality of Service for this message. When omitted, it will use the default values. |
| `qos.priority` | `$priority-type` (optional) | Relative scheduling priority for this message, from `"fss/qos/priority/realtime"` (highest) down to `"fss/qos/priority/background"` (lowest). Defaults to `"fss/qos/priority/data"`. |
| `qos.reliability` | `$reliability-type` (optional) | Whether delivery must be guaranteed (`"fss/qos/reliability/reliable"`) or may be dropped under load (`"fss/qos/reliability/best-effort"`, the default). |
| `qos.congestion-control` | `$congestion-control-type` (optional) | Behaviour under transport congestion: drop the message (`"fss/qos/congestion/drop"`, the default) or block until it can be sent (`"fss/qos/congestion/block"`). |
| `payload` | `any` | The policy-specific content. Its required shape is defined by the schema for the policy named in `policy`, not by the envelope itself; see chapters 4–11 for the standard policies. |

The `/v1` segment in each `$policy-type` value is a versioning scheme that supports the evolution of the FSS standard over time. As the standard evolves, future revisions may introduce schema changes that differ from previous definitions. By embedding the version in the `$policy-type` named value, participants can unambiguously identify which version of a policy schema a given message conforms to, and independently-built implementations can negotiate compatibility without a separate handshake. A participant that receives a `$policy-type` value with an unknown version may treat the message as an extension and ignore it, consistent with the general extensibility rule.

The publisher may include an optional `qos` object to control transport behaviour. If the `qos` object is omitted entirely, all three fields take their defaults: `priority` defaults to `"fss/qos/priority/data"`, `reliability` defaults to `"fss/qos/reliability/best-effort"`, and `congestion-control` defaults to `"fss/qos/congestion/drop"`. An implementation may bind each field onto its transport's own QoS mechanism.

Both `$policy-type` and the three QoS socket types (`$priority-type`, `$reliability-type`, `$congestion-control-type`) are CDDL type sockets (designated with `$`); the values above are the standard's canonical sets, explicitly designed to support application-specific schema definitions. An application adding its own policy type or QoS value appends a `/=` assignment without touching the standard's CDDL, see example below.

*Example: Application extending `$policy-type` and QoS socket types*

```cddl
$policy-type /= "my-app/policy/sensor-config/v1"
$priority-type /= "my-app/qos/priority/critical"
$reliability-type /= "my-app/qos/reliability/guaranteed"
```

Application-specific policy names should be UTF-8 strings and should use a reverse-domain or application-prefix convention (e.g., `"my-app/policy/sensor-config/v1"` rather than `"sensor-config"`) to avoid collision with future FSS-defined policy names. A participant that encounters an unknown `$policy-type` value may treat the message as an application-specific extension and ignore it. It is not a protocol error.


`payload` is `any` type on the message envelope. The envelope itself does not validate inner content. The normative constraint on what a conformant payload must contain for each standard policy value lives in that policy's own schema (chapters 4–11). For application-specific policy types, the payload content is entirely defined by the application.

### 3.3 Binary discrimination of socket types

Most socket types in this proposed standard are string-valued: `$policy-type` (see 3.2), `$transaction-data-type` (see 8.3), and any application-defined extensions. In text-based encodings such as JSON, a participant reads the string value directly and dispatches on it. In compact binary encodings where string fields are costly or absent, a participant may need to discriminate the socket type before it can decode the associated payload or data field.

The standard defines one mechanism for this, applicable to all string-valued socket types: **FNV-1a 32-bit** applied to the **UTF-8 encoded socket value string**. The constraints on the input are:

- The input must be the UTF-8 encoding of the socket value string exactly as defined, e.g., `"fss/policy/topology/v1"`, `"fss/dt/uint16"`, `"my-app/policy/sensor-config/v1"`, with no surrounding quotes, no whitespace padding, and no null terminator.
- Application-specific socket values must follow the reverse-domain or application-prefix naming convention (e.g., `"my-app/type"`) to ensure the resulting hash does not collide with any FSS-defined canonical value.

Standardizing the algorithm means two independently-built participants always agree on the hash value for a given socket string, without any out-of-band coordination. Whether to include a hash field alongside the string value in the wire format is application-defined. A text-based data exchange has no need for it; a binary exchange may include it as a prefix, a header field, or any other framing its protocol supports.

### 3.4 Wire encoding discrimination

A related but distinct concern is how a participant knows which wire encoding (JSON, CBOR, etc.) the `message` envelope itself uses before it can decode it. Since the `policy` field that identifies the message type sits *inside* the encoding, a participant cannot read it without already knowing the encoding, a bootstrapping dependency. A conformant implementation must therefore resolve this before the participant touches the payload, using one of the following approaches: fixing a single encoding for all messages on a given transport (simplest and recommended); using a transport's own encoding metadata if available, or adding a transport-specific framing prefix before each encoded message. Which approach is used is application-defined, but the requirement that the participant can determine the encoding before decoding the envelope is a conformance constraint.

---

## 4. Topology policy

### 4.1 Introduction

A topology describes the structure of one deployed distributed simulation: which nodes exist, how they connect, and — optionally — which simulation participant is associated to which node. It is the concrete answer to the composition question raised in section 1.1: before a federated simulation can run at all, every participant needs a shared, machine-readable description of what's being composed, rather than each simulation node inferring the system's shape from its own configuration. The topology schema is exactly that description, authored once by the simulation view as *intent*, and read by every simulation node  to understand the context in which it operates.

### 4.2 Policy definition

The structure of the distributed simulation — a deployable graph, together with its nodes and edges — is defined using the format shown in Schema definition 2.

*Schema definition 2. The topology schema and its node/edge sub-structures, in CDDL.*

```cddl
topology = {
  id: tstr,
  nodes: [* topology-node],
  edges: [* topology-edge],
}

topology-node = {
  id: tstr,
  type: tstr,
  instance: tstr / null,
  ? params: { * tstr => any },
  ? graph_id: tstr,
}

topology-edge = {
  id: tstr,
  initiator: tstr,
  initiatorHandle: tstr,
  target: tstr,
  targetHandle: tstr,
  quantum: float64,
  ? imp: tstr,
}
```

Table 3 gives the field-level meaning of each.

*Table 3. Field definitions of the topology schema.*

| Field | Type | Meaning |
|---|---|---|
| `id` | `tstr` | Identifier for this *model*, the graph/topology itself. Stable across reruns and across redeploys that just edit the same model; two deploys with different `nodes`/`edges` but the same `id` are two distinct edits of one model. |
| `nodes` | `[* topology-node]` | Every node in the graph. |
| `nodes[].id` | `tstr` | Unique identifier for this node within the graph. |
| `nodes[].type` | `tstr` | Factory key a simulation node uses to construct the right local model. The reserved value `"boundary"` marks the single pseudo-node inside a nested graph whose handles mirror its parent composite node's ports by name, see 4.4. |
| `nodes[].instance` | `tstr / null` | Explicit instance override (a `participant_id`), or `null` to let it auto-resolve. See 6.1 for how this is resolved. |
| `nodes[].params` | `{ * tstr => any }` (optional) | Constructor/parameterization arguments, opaque to the schema itself. Omitted when a node has no parameters. |
| `nodes[].graph_id` | `tstr` (optional) | When present, this node is composite: the value is the `id` of another, complete `topology` message nested beneath it. Omitted for an ordinary individual node — see 4.4. |
| `edges` | `[* topology-edge]` | Every connection between two nodes. |
| `edges[].id` | `tstr` | Unique identifier for this edge within the graph. |
| `edges[].initiator` / `target` | `tstr` | The `id`s of the two nodes this edge connects. |
| `edges[].initiatorHandle` / `targetHandle` | `tstr` | Named ports on the initiator/target node. |
| `edges[].quantum` | `float64` | Minimum simulated-time lookahead bound for this edge, required if it connects nodes hosted by different participants, not a wall-clock network-latency margin (see chapter 7). |
| `edges[].imp` | `tstr` (optional) | Name of the transport binding (message bus) this edge's `transaction` traffic should be routed over. Absent means the implementation's default bus. See below for how this differs from node instance resolution. |

`imp` is a symbolic name, not a connection descriptor: it identifies which transport to use, not how to reach it. Each `imp` name must be uniquely associated with one message bus implementation; resolving the name to actual transport parameters (address, port, protocol, or whatever the binding requires) is implementation-defined.

### 4.3 No decomposed addressing

An alternative is to publish each node/edge as its own message rather than one atomic structure. Reconstructing one *consistent* graph from many independent messages requires either a full sweep or a generation marker, and since simulation nodes generally need the full graph atomically before building their local model regardless, the consistency requirement cancels out the benefit. Therefore, this standard proposes a single atomic topology message per deploy.

### 4.4 Hierarchical composition

A topology node may be *composite*: rather than (or in addition to) resolving to a single `participant_id`, it points — via `nodes[].graph_id` — at another, complete `topology` message nested beneath it. That nested message is an ordinary topology in every respect: same schema, same policies. Itself potentially containing further composite nodes. There is deliberately no separate schema or node type for "composite"; a node is composite purely because its `graph_id` is present, and an ordinary individual node purely because it is absent.

Whether a composite node is actually distributed is not decided in `topology` at all, but in `assignment`: it may resolve to an explicit `participant_id` like any other node, collapsing its entire nested subgraph onto one entity, since nothing needs to cross a process boundary if one entity hosts all of it, or it may resolve to `"delegate"` (see 6.2), leaving the nested graph's own individual nodes to publish their own separate `assignment` entries instead. Composability is therefore a *structural option* in the topology, with the actual decision deferred to resolution time, the same way instance assignment and capability are decided after the fact rather than declared up front (see 6.1).

An edge connecting to a composite node never resolves through the nesting; it always terminates at the composite node's own `id`, using `initiatorHandle`/`targetHandle` as named boundary ports, exactly as it would for an ordinary node. The correlation between an external port and what it actually connects to inside the nested graph is established by a single reserved pseudo-node, `type: "boundary"`, present inside the nested graph: its handle names mirror the parent composite's handle names exactly, and that shared name is the entire mechanism: the same handle name across the two messages means the same port. A `"boundary"` node carries no `participant_id` of its own; it marks a connection point, not an executing entity.

---

## 5. Capability policy

### 5.1 Introduction

A simulation node's capability is what it declares itself able to do, in terms of capability attributes. It exists because instance resolution (chapter 6) needs input from the simulation node side, not just from the topology side. A node type named in a topology message means nothing until at least one simulation node has said it can actually support that type. Capability is therefore the bottom-up half of the resolution: simulation nodes advertise what they can do, independently of the intended topology, and a configuration authority (see 2.6) matches that advertisement against what's being requested.

Because topology and capability are published independently, a topology deploy or redeploy and a participant's capability announcement can arrive in either order, or with an arbitrary delay between them. A conformant configuration authority must resolve against whatever capability state is currently known at the time it evaluates a topology, not against a snapshot captured at deploy time; it must not assume that a participant seen before a redeploy is now stale, nor that a redeploy invalidates or requires re-announcement of unrelated capability. An implementation must be able to handle policies arriving in arbitrary order and must not treat a required capability that has not yet been observed as an error in itself; only once an implementation-defined timeout is exceeded without the capability appearing should this be flagged as unresolved.

### 5.2 Policy definition

Each simulation node advertises its capability using the structure shown in Schema definition 3. The `participant_id` uniquely identifies this specific running instance; the `participant_type` identifies what type it is. Multiple participants of the same type may exist simultaneously; for example, a topology with two `cpu` nodes requires two separate participants both announcing `participant_type: "cpu"` but with distinct `participant_id` values (e.g. `"cpu0"` and `"cpu1"`). Each `participant_id` may appear at most once in the assignment schema; a given participant hosts exactly one topology node.

*Schema definition 3. The capability schema in CDDL.*

```cddl
capability = {
  participant_id: tstr,
  participant_type: tstr,
  attributes: { * tstr => any },
  ? interfaces: [* port],
  priority: uint,
}

port = {
  name: tstr,
  type: $port-type,
  data_type: $transaction-data-type,
}

$port-type /= "fss/porttype/initiator" /
              "fss/porttype/target"
```

Table 4 gives the field-level meaning of each.

*Table 4. Field-by-field definition of the capability schema.*

| Field | Type | Meaning |
|---|---|---|
| `participant_id` | `tstr` | Identifier of the simulation node advertising this capability. |
| `participant_type` | `tstr` | The node type this participant implements — corresponds to the `type` field of the `topology-node` it is assigned to host. |
| `attributes` | `{ * tstr => any }` | A free-form map of capability attributes, e.g., features, performance characteristics, or any other properties the configuration authority may use when resolving a node's instance. The content and matching logic are entirely application-specific. |
| `interfaces` | `[* port]` (optional) | Port declarations for this participant's node type. Each entry names a port, its type (`fss/porttype/initiator` or `fss/porttype/target`), and the mandatory data type that flows on it. Allows pre-validation of topology edges at authoring time. |
| `interfaces[].name` | `tstr` | The handle name — identical to the `initiatorHandle` or `targetHandle` value used on a `topology-edge` connecting to this port. |
| `interfaces[].type` | `$port-type` | Whether this port is an initiator (`fss/porttype/initiator`) or a target (`fss/porttype/target`). |
| `interfaces[].data_type` | `$transaction-data-type` | The data type that flows on this port. Must match the `data_type` field of any `transaction` message carried on the connected edge. |
| `priority` | `uint` | Static tiebreaker, consulted when two participants are otherwise equally capable. Higher value means higher preference. |

How this is propagated — push-based presence, polling, or otherwise — is an implementation choice (Part B describes one such mechanism); the **content**, such as participant identity, hostable types, capability attributes, and priority, is the standardized part.

The `participant_type` field identifies what node type this participant implements — it must correspond to the `type` field of the `topology-node` it is assigned to host, establishing a clear distinction between the instance name (`participant_id`) and the component type (`participant_type`). Since each participant hosts exactly one simulation node, the optional `interfaces` field is a flat list of port declarations for that node type, with type (`fss/porttype/initiator` or `fss/porttype/target`) and a mandatory `data_type` identifying what flows on it. A simulation view receiving capability messages with `interfaces` populated can validate topology edges at authoring time — checking that `initiatorHandle` and `targetHandle` values match declared port names, that port types are compatible, and that the edge's transaction data type matches the declared port `data_type` — rather than discovering mismatches only at elaboration time. Participants that do not declare interfaces remain fully conformant.

---

## 6. Assignment policy

### 6.1 Introduction

Instance resolution can be driven top-down (explicit user instance override, part of the topology schema) or bottom-up (capability advertised by simulation nodes), and both inputs feed one resolution step regardless of which configuration mechanism performs it (see 2.6). The user assigns a node to a specific participant via the authoring simulation view by setting an explicit instance override on the topology node, published as part of intent; an explicit value is absolute and always wins over auto-resolution. The override names a `participant_id` — a specific instance — not a type. If a topology contains multiple nodes of the same `type` (e.g. two `cpu` nodes), each must be assigned to a distinct participant with a unique `participant_id`; they cannot both resolve to the same participant. Resolving the override against a node's advertised capability is the configuration authority's job (see 2.6), not the simulation view's.

Why does the resolved outcome need its own schema at all, rather than just being computed locally from topology and capability? Because the override on the topology node is *intent* (what the user asked for), while the outcome is a *decision* (what actually happened), and the two can differ. A node overridden to a `participant_id` that doesn't exist, or can't host that node's type, resolves to `unresolved` while the topology schema still carries the original request unchanged. Keeping the override in the topology means that the request survives even while unsatisfiable, available to resolve against the moment a matching simulation node appears, rather than being lost the instant it can't be satisfied. It's also why a simulation node going offline mid-run (see 6.3) only ever changes the assignment side: the user's request hasn't changed just because a participant disappeared, so there's nothing for the topology schema to update. A simulation view renders these fields directly from the two schemas; it never computes them locally. The proof-of-concept in Part B shows how the user interface could represent these fields internally.

### 6.2 Policy definition

A node's resolved instance is published using the structure shown in Schema definition 4. Table 5 gives the meaning of each schema field.

A conformant simulation node must subscribe to both the `topology` and `assignment` policies. The `topology` message provides the graph structure: which edges connect to the node, their handle names, and their `quantum` values. The `assignment` messages (for all nodes, not just its own) provide the peer resolution: by joining `topology.edges[].initiator` or `topology.edges[].target` against `assignment.node_id`, a simulation node can derive the `participant_id` of every peer it must communicate with. This join is trivial and fully decentralized: no coordinator is required, and no additional field is needed on the wire. The simulation node should complete this derivation before advancing past `fss/phase/end_of_elaboration`.

*Schema definition 4. The assignment schema in CDDL.*

```cddl
assignment = {
  node_id: tstr,
  participant_id: tstr / null,
  resolution: "explicit" / "auto" / "unresolved" / "delegate",
}
```

*Table 5. Field-by-field definition of the assignment schema.*

| Field | Type | Meaning |
|---|---|---|
| `node_id` | `tstr` | The topology node this assignment resolves. |
| `participant_id` | `tstr / null` | The simulation node hosting this node; `null` when `resolution` is `"unresolved"` or `"delegate"`. |
| `resolution` | `"explicit" / "auto" / "unresolved" / "delegate"` | How `participant_id` was determined, see 6.1 and 5.3. `"delegate"` applies only to a composite node (see 4.4): it is deliberately left unhosted because its nested children are individually assigned instead, distinct from `"unresolved"`, which means no match was found. |


### 6.3 Conflict and failure handling

Resolution doesn't always succeed cleanly on the first attempt, and the system it resolves against isn't static; simulation nodes can come and go while a run is in progress. Two distinct situations follow from this: a *conflict*, where the available capability doesn't cleanly match what's requested (none, or more than one, simulation node qualifies), and a *failure*, where a previously resolved simulation node disappears mid-run. Neither is treated as fatal to the deploy as a whole; both resolve to a republished assignment reflecting the new state, which any simulation view picks up the same way it picks up any other assignment update.
Table 6 covers both cases:

*Table 6. How instance-resolution conflicts, simulation node failures, and composite-node delegation are handled.*

| Condition | Resolution |
|---|---|
| No simulation node advertises a matching type | `resolution: "unresolved"`; pre-deploy validation rejects deploy |
| Multiple simulation nodes advertise the same type | Each is a distinct instance with a unique `participant_id`; the configuration authority assigns each topology node of that type to a different participant instance, using `attributes` and `priority` as tiebreakers when no explicit instance is set. If the number of topology nodes of a given type exceeds the number of available participants of that type, the remaining nodes resolve to `resolution: "unresolved"`. |
| An explicit `instance` names a `participant_id` that has not yet appeared | The configuration authority waits for that participant to announce its capability; once it does, `resolution: "explicit"` is published. If the participant does not appear within an implementation-defined timeout, the assignment is published as `resolution: "unresolved"`. Whether the timeout value is configurable and how it is signalled to the simulation view are implementation-defined. A future revision may standardize a timeout mechanism. |
| A simulation node goes offline mid-run | Its capability/presence disappears; dependent assignments are recomputed and re-published; affected nodes flip to `unresolved` live in the simulation view |
| A composite node's nested subgraph is to be distributed across multiple simulation nodes, rather than collapsed onto one | `resolution: "delegate"`; the composite node itself carries no `participant_id`, and its nested individual nodes (see 4.4) are resolved independently via their own assignment entries |

---

## 7. Time advancement policy

### 7.1 Introduction

Each node's simulation time advances independently of every other node's, and independently of wall-clock time, since a node may run far faster or slower than real time. If simulation node A is at simulated time *t=50ns* and simulation node B is at *t=80ns*, a signal change at A's *t=52ns* propagating to B may arrive after B has already committed past that point, causing a causality violation.

A second, distinct risk comes from the message bus itself, and it isn't about latency *magnitude*, it's about delivery *order*. Two message categories are involved: `transaction` (the actual data) and `time` (an announcement that it's safe to advance). These travel independently, with no guaranteed relative ordering between them. A small announcement could overtake a larger, earlier-sent data message in transit, letting a peer cross a synchronization point before the data it depended on has actually arrived; a lost update, regardless of how large or small the network latency happens to be. To mitigate this risk, a delivery-ordering guarantee is required, which is discussed in section 7.3.

### 7.2 Policy definition

A simulation node's synchronization announcement uses the structure shown in Schema definition 5. Table 7 gives the meaning of each schema field.

*Schema definition 5. The time advancement schema in CDDL.*

```cddl
time = {
  participant_id: tstr,
  next_sync_time_sec: float64,
}
```

*Table 7. Field-by-field definition of the time advancement schema.*

| Field | Type | Meaning |
|---|---|---|
| `participant_id` | `tstr` | The simulation node making the announcement. |
| `next_sync_time_sec` | `float64` | The simulated time (sec) up to which this simulation node guarantees every `transaction` message it intends to send has already been published. |

`next_sync_time_sec` is deliberately phrased as "the next point at which this simulation node might affect a peer," not "the next event," so it applies equally to a discrete-event kernel's next scheduled event, a continuous solver's next communication/macro-step boundary, or any other stepping discipline's next checkpoint. Any conformant simulation node must be able to publish and consume this schema.

What actually makes this safe is a **delivery-ordering guarantee**, not a **wall-clock latency margin**: a simulation node may only publish a `time` advancement announcement for time T after every `transaction` message it intends to send with an effective time at or before T has already been published, and the choosen message bus must preserve that publish order as delivery order for any node depending on it. A fixed `quantum` cannot substitute for this. Simulated time is decoupled from wall-clock time; a node may run at any multiple of real time, so a margin expressed in simulated seconds cannot be meaningfully compared against a latency measured in wall-clock seconds; they are quantities in two different domains, and no amount of matching units bridges that without also knowing each node's real-time execution factor, which nothing in this architecture tracks. `quantum` (see 4.2) serves a different, narrower purpose instead: it is the simulated-time lookahead bound the synchronization algorithm itself uses to decide how far a node may advance before checking in (see 7.3); a barrier property of the topology model, and independent of the infrastructure used for the distributed simulation.

### 7.3 The synchronization algorithm is not standardized

What a simulation node does with peers' `next_sync_time_sec` announcements — a conservative lock-step barrier, an optimistic scheme with rollback, or something else — is an implementation choice, as long as it respects the `quantum` lookahead bound from the topology schema, the delivery-ordering guarantee between `transaction` and `time` (see 7.2), and emits/consumes the time schema for any interoperating peers. Part B describes one such algorithm in detail.

---

## 8. Edge transaction policy

### 8.1 Introduction

Every edge in the topology graph requires some sort of translation between the simulation nodes: an egress half at the initiator node, an ingress half at the target node. What varies per edge is only the data type and local binding; the standardized part is the envelope they exchange; the binding to any particular simulation node-specific data object or API is implementation-defined.

### 8.2 Policy definition

An edge transaction exchange uses the structure shown in Schema definition 6. Table 8 gives the  meaning of each schema field.

*Schema definition 6. The edge transaction schema in CDDL.*

```cddl
transaction = {
  edge_id: tstr,
  data_type: $transaction-data-type,
  data: $transaction-data,
}
```

*Table 8. Field-by-field definition of the edge transaction schema.*

| Field | Type | Meaning |
|---|---|---|
| `edge_id` | `tstr` | The topology edge this transaction is carried over. |
| `data_type` | `$transaction-data-type` | Wire type tag the participant uses to select a codec; canonical values are standardized in section 8.3. Application-specific types may be added via `/=`. |
| `data` | `$transaction-data` | The payload value; its structure is defined by `data_type`. Application-specific transaction semantics (e.g., request/response correlation, timing annotations, addressing) are embedded in the application-defined `data_type` payload rather than in the envelope. |

This is the standardized contract for data exchange at the edges. The envelope is intentionally minimal: only `edge_id` (routing), `data_type` (codec selection), and `data` (payload) are standardized. All application-specific transaction semantics — such as request/response correlation, timing annotations, addressing, or side-channel metadata — are defined within the application's own `$transaction-data-type` extension, not in the envelope itself.

### 8.3 Transaction data type registry

`data_type` and `data` only achieve real interoperability if every implementation agrees on what each `data_type` string means, otherwise two independently-built simulation nodes could each invent their own tag for "this is a 16-bit unsigned integer" and silently disagree. This registry is the standardized answer: a fixed set of canonical `data_type` values and the exact CDDL shape `data` must take for each, given in Schema definition 7.

*Schema definition 7. Transaction data type registry in CDDL.*

```cddl
; Transaction data_type values and the shape `data` must take for each.
$transaction-data-type /= "fss/dt/bool" / "fss/dt/int8" / "fss/dt/int16" /
                          "fss/dt/int32" / "fss/dt/int64" / "fss/dt/uint8" /
                          "fss/dt/uint16" / "fss/dt/uint32" / "fss/dt/uint64" /
                          "fss/dt/float32" / "fss/dt/float64" / "fss/dt/bytes"

int8   = -128..127
int16  = -32768..32767
int32  = -2147483648..2147483647
int64  = -9223372036854775808..9223372036854775807
uint8  = 0..255
uint16 = 0..65535
uint32 = 0..4294967295
uint64 = 0..18446744073709551615

$transaction-data /= bool / int8 / int16 / int32 / int64 /
                     uint8 / uint16 / uint32 / uint64 /
                     float32 / float64 / bstr
```

Table 9 spells out what each canonical type means and its notes:

*Table 9. The transaction `data_type` values and the CDDL shape `data` takes for each.*

| `data_type` | Shape of `data` | Notes |
|---|---|---|
| `bool` | `bool` | — |
| `int8` / `int16` / `int32` | integer in range | — |
| `int64` | integer in range | CBOR's major type 1 represents 64-bit signed integers natively and exactly; no precision loss, unlike JSON's number type past 2^53. A binding that chooses to encode `transaction` as JSON instead of CBOR must represent `int64`/`uint64` as a decimal string instead, to avoid that precision loss; this is a binding-level encoding concern, not part of the canonical shape. |
| `uint8` / `uint16` / `uint32` | integer in range | — |
| `uint64` | integer in range | Same JSON caveat as `int64`, via CBOR's major type 0. |
| `float32` / `float64` | floating-point | — |
| `bytes` | `bstr` | Native CBOR byte string; a binding encoding `transaction` as JSON instead would represent this as a base64 string, since JSON has no native byte-string type. |

A binding *may* define additional, simulation node-specific `data_type` values for structured or composite payloads beyond this list (e.g., a fixed-layout struct specific to one simulation node). Doing so is conformant, since `$transaction-data-type` is extensible, but the shape of `data` for any such value is then an agreement between the specific simulation nodes that understand it, without any out-of-band coordination. A companion registry of well-known `$transaction-data-type` payloads could be defined, with their associated CDDL schemas. Whether such a registry should be part of the FSS standard itself or maintained as a separate companion registry or document is an open question, and listed in chapter 12.

---

## 9. Phasing policy

### 9.1 Introduction

The time policy in chapter 7 coordinates simulated-time advancement once a run is already executing. It says nothing about the milestones before and after that: has every simulation node finished building its local model and is ready to begin; has every simulation node finished running and may now report results and tear down. The telemetry schema's `fss/telemetry/default` domain carries a `run_state` field (see 11.3) that gives observability into which phase a node currently believes itself to be in, but observability is not coordination, and telemetry must never become the basis for a decision, so nothing may use `run_state` to gate a transition the way a quantum gates simulated time. This gap mirrors a distinction IEEE 1516 (HLA) has drawn for decades: its time management services and its separate synchronization-point services are kept deliberately apart, because federated simulation needs both, and conflating them causes exactly the kind of accidental coupling this document has avoided elsewhere.

### 9.2 Policy definition

A milestone announcement uses the structure shown in Schema definition 8. Table 10 gives the meaning of each schema field.

*Schema definition 8. The phase schema and its extensible `$phase-type` socket type, in CDDL.*

```cddl
phase = {
  participant_id: tstr,
  phase: $phase-type,
  index: uint,
  ready: bool,
  gating: bool,
}

$phase-type /= "fss/phase/construction" /
               "fss/phase/elaboration" /
               "fss/phase/before_end_of_elaboration" /
               "fss/phase/end_of_elaboration" /
               "fss/phase/start_of_simulation" /
               "fss/phase/simulation" /
               "fss/phase/end_of_simulation" /
               "fss/phase/cleanup" /
               "fss/phase/destruction"
```

*Table 10. Field-by-field definition of the phase schema.*

| Field | Type | Meaning |
|---|---|---|
| `participant_id` | `tstr` | The simulation node making the announcement. |
| `phase` | `$phase-type` | Which phase (see 9.3) this announcement concerns. |
| `index` | `uint` | The execution index of this phase. FSS reserves values 1 – 899 for its phases (see 9.3) |
| `ready` | `bool` | Whether this node has reached `phase` and considers itself ready to proceed past it. |
| `gating` | `bool` | Whether this phase is a hard rendezvous point: `true` means peers should wait for `ready: true` from every other node before advancing past it; `false` means the announcement is observational only, and peers should not block on it. Set by the publishing node per announcement, not fixed by the phase name; see 9.4 for recommended defaults. |

The `phase` and `index` fields carry complementary information: `phase` identifies what is happening (human-readable, semantically meaningful); `index` determines when it happens (numeric, used for ordering). A conformant implementation must ensure these are consistent — the `index` value must correspond to the canonical index defined in Table 11 for FSS standard phases, or an agreed application-specific index for custom phases. If a conflict is detected between `phase` and `index` (e.g. a subscriber recognizes the phase name but its canonical index differs from the announced `index`), the `index` value takes precedence for ordering purposes. The `phase` name is treated as informational in that case.

### 9.3 Phases definitions and ordering

The phase names are deliberately chosen to cover the common simulation lifecycle milestones across a wide range of simulation kernels and tools. Table 11 lists the full set with their canonical index, phase name and meaning.

*Table 11. The phase index, name and meaning.*

| Index | Phase | Meaning |
|---|---|---|
| 1 – 99 | `fss/phase/construction` | Model topology is being received and local model instances are being created. |
| 100 – 199 | `fss/phase/elaboration` | Model hierarchy under construction. |
| 200 – 299 | `fss/phase/before_end_of_elaboration` | Still constructing; late additions still permitted. |
| 300 – 399 | `fss/phase/end_of_elaboration` | Construction complete; hierarchy and connections are final. |
| 400 – 499 | `fss/phase/start_of_simulation` | Final setup immediately before simulation time begins advancing. |
| 500 – 599 | `fss/phase/simulation` | Executing; simulated time advancing. |
| 600 – 699 | `fss/phase/end_of_simulation` | Run has reached its termination condition; final reporting. |
| 700 – 799 | `fss/phase/cleanup` | Clear and/or delete dynamic objects, if any. |
| 800 – 899 | `fss/phase/destruction` | Fully torn down; no further activity expected. |
| ≥ 900 | *(application-defined)* | Available for application-defined post-simulation phases. |

FSS phases use an `index` value shown in Table 11, with each phase anchoring the start of a 100-value  range. Application-defined phases added via `$phase-type /= ...` may use any `index` value within the appropriate range (e.g., 50 within the construction phase, 150 within the elaboration phase, etc.). FSS reserves the canonical index values (1, 100, 200, …, 800) to indicate the start of the next phase. Index values ≥ 900 are available for application-defined post-simulation phases. Two participants seeing the same `index` value always agree on execution position, regardless of what other phases each knows about.

`$phase-type` is declared as a CDDL type socket (extended here via `/=`), not a closed choice, so a simulation kernel without an equivalent breakdown may collapse several of these into one it does support, and a simulation kernel needing a finer-grained breakdown (e.g., an explicit checkpoint/restore step) may add to the set without touching this schema.

### 9.4 Coordination pattern

How a simulation node detects that its peers are ready — polling `phase` announcements, a broker-side aggregation, or something else — is an implementation choice, the same way the time synchronization algorithm is (see 7.3). What is not optional: when a node's own announcement for a phase carries `gating: true`, it must not advance past that phase until it has observed `ready: true` from every other node currently part of the run, and its own `ready: true` announcement must be honest, published only once the corresponding work is genuinely complete. The natural pattern mirrors the time advancement approach: each node announces `ready: true` for its current phase once it has reached it, and locally observes when every other node currently part of the run has done the same, then advances on its own — decentralized — consistent with how configuration authority and orchestration are both implementation-defined in this standard (see 2.6, 2.7).

Whether a given phase is worth gating is carried on the announcement itself, via the `gating` field (see 9.2), not fixed by the phase name. As a recommended default: `end_of_elaboration`, `start_of_simulation`, and `end_of_simulation` are natural rendezvous points worth publishing with `gating: true`, since proceeding early genuinely risks acting on an incomplete topology, starting before every peer is ready, or tearing down before peers have finished reporting. `simulation` is typically published with `gating: false`: a node's own time advancing activity (see chapter 7) already gives continuous evidence that its peers are running, so a separate blocking rendezvous adds little. `pause` and `resume` have no phase transition to gate at all — a paused node remains in the `simulation` phase, and the distinction is instead surfaced only through the telemetry policy's `run_state` field (see 10.2, 11.3), which is observational and never itself the basis for a decision. An application may deviate from these defaults, for example publishing every phase with `gating: false` in a single-node deployment with no peers to rendezvous with, where phase coordination degenerates to a no-op regardless.

---

## 10. Control policy

### 10.1 Introduction

The phase policy (see chapter 9) let a simulation node report where it has gotten to. This policy has no control capabilities, that is, offers no means to start, pause, resume, or stop a distributed simulation. A dedicated control policy is introduced to handle these specific aspects.

A control request is *intent*, not a decision,  in exactly the sense a topology instance override is intent (see 6.1): authoring one doesn't decide anything, any more than pressing a pause button decides that every node is actually free to pause this instant. Whether, when, and how the request is actually honored is for the simulation nodes to work out among themselves, using the same decentralized coordination already used for phase transitions (see 9.4), and  never something the requester dictates. A simulation view, or any simulation node, may publish a request; none of them are thereby granted authority over the outcome, that remains for the simulation nodes to resolve among themselves.

### 10.2 Policy definition

A control request uses the structure shown in Schema definition 9. Table 12 gives the meaning of each schema field.

*Schema definition 9. The control schema in CDDL.*

```cddl
control = {
  topology_id: tstr,
  request_id: tstr,
  command: $command-type,
}

$command-type /= "fss/command/start"  /
                 "fss/command/pause"  /
                 "fss/command/resume" /
                 "fss/command/stop"
```

*Table 12. Field-by-field definition of the control schema.*

| Field | Type | Meaning |
|---|---|---|
| `topology_id` | `tstr` | Identifies which topology this control request concerns. |
| `request_id` | `tstr` | Unique identifier for this request, allowing its eventual outcome to be correlated against subsequent `phase` announcements. |
| `command` | `$command-type` | The requested transition: `fss/command/start`, `fss/command/pause`, `fss/command/resume`, or `fss/command/stop`. Never itself a phase value or evidence that a transition occurred — see the paragraph below. |

A control request changes `run_state`, not `phase`. Honoring `start` or `stop` does correspond to a phase milestone a node already reports through `phase` (see 9.2): `start` toward `start_of_simulation`/`simulation`, `stop` toward `end_of_simulation`. `pause` and `resume`, by contrast, have no corresponding phase transition at all: a paused node remains in the `simulation` phase, since simulated time has simply stopped advancing rather than the node moving to a different milestone. The distinction between paused and actively advancing is instead surfaced only through the telemetry policy's `run_state` field (see 11.3: `fss/runstate/paused` / `fss/runstate/running`), which is observational and, like `phase`, never itself the basis for a decision (see 10.3).

### 10.3 Scope and resolution

This version of the schema deliberately omits any field naming which node or subset of the run a request targets. Every request is graph- and run-wide. This is a narrower starting point than instance assignment and phase, both of which are already per-node; whether finer-grained control (pausing one participant while others continue) is something a future revision should add is an open question (see chapter 12).

Resolving a request into actual phase transitions is not standardized any more than instance resolution or phase coordination is. The natural pattern mirrors both: each simulation node observes the request, decides locally whether and when it is safe to honor it, and reports the outcome the same way it always does, through `phase` (see 9.2), not through this schema. `control` only ever carries the request; it is never itself evidence that a transition occurred.

---

## 11. Telemetry policy

### 11.1 Introduction

Telemetry is introduced to address the concern of observability: information about the simulation infrastructure itself: run state, simulated time, time advancement notification, peer/simulation node presence, distinct from topology, capability, and assignment info, and from transaction data, and purely observational by design.

Telemetry is deliberately generic at the envelope level. Rather than fixing the field set directly on the envelope, the schema standardizes only what every telemetry message must carry (11.2), and scopes the self-reported status fields into a single canonical `fss/telemetry/default` domain (11.3): `run_state`, `active_edge_ids`, `wall_clock_epoch_ms`, `sim_time_sec`, and `next_sync_time_sec` all travel together on every telemetry message. This keeps the envelope open for a future domain to be added via `/=` without disturbing the default shape every implementation already relies on.

No single "global summary" message should be published by a coordinator that pre-aggregates telemetry across all participants. That reintroduces centralized authority in telemetry form, regardless of how cleanly it's schematized. Telemetry remains decentralized per participant; every consumer aggregates independently, merging the latest message per `participant_id`.

Rather than a simulation node self-reporting a peer count (which can drift), any observer should derive peer/simulation node counts by querying or subscribing to whatever presence mechanism the binding offers. The count becomes a computed view, not a value any component maintains.

Because `wall_clock_epoch_ms` travels on every telemetry message, a consumer can judge staleness directly from the message it just received, without needing to correlate against any other message from the same `participant_id`.

### 11.2 Policy definition

A simulation node's self-reported status uses the structure shown in Schema definition 10. Table 13 gives the meaning of each schema field.

*Schema definition 10. The telemetry schema in CDDL.*

```cddl
telemetry = {
  participant_id: tstr,
  data_type: $telemetry-data-type,
  data: $telemetry-data,
}
```

*Table 13. Field-by-field definition of the telemetry schema.*

| Field | Type | Meaning |
|---|---|---|
| `participant_id` | `tstr` | The simulation node reporting this telemetry. |
| `data_type` | `$telemetry-data-type` | Which observability domain this message reports on; extensible via `/=`. |
| `data` | `$telemetry-data` | The domain payload; its structure is defined by `data_type`. |

### 11.3 Telemetry data type registry

`data_type` and `data` only achieve real interoperability if every implementation agrees on what the type contains, the same reasoning that motivates the `$transaction-data-type` registry in 8.3. This registry is the standardized answer for telemetry: a single canonical domain covering every self-reported status field, given in Schema definition 11.

*Schema definition 11. The telemetry data type registry in CDDL.*

```cddl
; Standardized telemetry data_type value.
$telemetry-data-type /= "fss/telemetry/default"

telemetry-default = {
  run_state: $run-state-type,
  active_edge_ids: [* tstr],
  wall_clock_epoch_ms: uint,
  sim_time_sec: float64,
  next_sync_time_sec: float64,
}

$telemetry-data /= telemetry-default

$run-state-type /= "fss/runstate/initializing" /
                   "fss/runstate/running"      /
                   "fss/runstate/paused"       /
                   "fss/runstate/stopped"      /
                   "fss/runstate/error"
```

Table 14 gives the meaning of each field.

*Table 14. The canonical `fss/telemetry/default` domain and the CDDL shape `data` takes.*

| `data_type` | Field | Type | Meaning |
|---|---|---|---|
| `fss/telemetry/default` | `run_state` | `$run-state-type` | Phase state of this simulation node: `fss/runstate/initializing` (building its local model from the topology), `fss/runstate/running`, `fss/runstate/paused`, `fss/runstate/stopped`, or `fss/runstate/error`. Application-defined states may be added via `/=`. This field reports the same phase observation `run_state` has always provided; it does not gate, and is not itself, the `control` policy's pause/resume/stop authority (see 9.1, 10.3). |
| | `active_edge_ids` | `[* tstr]` | List of edge identifiers currently active on this participant. |
| | `wall_clock_epoch_ms` | `uint` | Real-world wall-clock timestamp this telemetry was published, used to detect staleness. |
| | `sim_time_sec` | `float64` | This simulation node's current simulated time. |
| | `next_sync_time_sec` | `float64` | The `next_sync_time_sec` most recently announced by this node (see 7.2). |

An application may define additional `$telemetry-data-type` domains via `/=` for its own observability needs, following the same convention as `$transaction-data-type` (see 8.3): a reverse-domain or application-prefix string to avoid collision with future FSS-defined domains, and the associated `data` shape agreed between the specific components that produce and consume it, without out-of-band coordination.

---

## 12. Open issues / Discussion topics

- **Transport binding proliferation.** Supporting multiple transport mechanisms (e.g., UDP, TCP, MQTT) is desirable to broaden adoption. Binding guidance per transport will likely be needed as companion documents or reference implementations, separate from the standardized schema definitions.
- **Wire encoding discrimination.** When a channel carries messages in more than one wire encoding (e.g., both JSON and CBOR), a participant cannot determine how to decode the `message` envelope until it already knows the encoding — a bootstrapping dependency (see 3.4).
- **Schema-vs-encoding boundary in practice.** CBOR's value-optimised encoding does not always preserve bit-width intent. A `uint8` value of 42 and a `uint32` value of 42 encode identically, making `$transaction-data-type` necessary to restore the sender's intended type. For application-specific custom types, the FNV-1a 32-bit hashing convention (see 3.3) ensures both sides agree on the type identifier, but both sides must still share the codec definition out-of-band. Whether this out-of-band dependency is acceptable or whether the standard should address it more explicitly remains an open question.
- **Control authority and scope.** The control policy (see chapter 10) lets a request for a phase transition be authored in a way that leaves orchestration implementation-defined (see 2.7); but exactly who is authorized to issue one, whether a future revision should let a request target a single node rather than the whole run, and how simultaneous or conflicting requests get resolved among the simulation nodes themselves, are all unresolved. Whether resolution needs its own quorum mechanism analogous to phase's (see 9.4), or can simply piggyback on it, is likewise open.
- **Real-time and virtual timing modes.** The current standard addresses virtual (non-real-time) simulation only: nodes advance simulated time as fast as computation allows, with `quantum` governing the synchronization lookahead window. Hybrid scenarios involving real-time participants (such as hardware-in-the-loop test benches) require a way to express that a node's `quantum` must be satisfied within a wall-clock deadline, not just in simulated time. A candidate extension is a `timing` field on `topology-node`, distinguishing `"real-time"` participants (which must meet wall-clock deadlines derived from `quantum`) from `"virtual"` participants (the current implicit default). This would give adapters a standardized, schema-level signal to enforce or report on real-time constraints, without affecting purely virtual deployments that omit the field.
- **Registry of well-known communication protocol type names.** The `$transaction-data-type` socket and the FNV-1a 32-bit hashing convention (see 3.3) together provide a generic, extensible mechanism for identifying application-specific data types. However, the standard currently defines no canonical set of names for well-known communication protocols. CAN frames, LIN frames, Ethernet frames, ARINC 429 words, and similar bus-level data types that are common across multiple simulation domains. Two independently-built adapters implementing the same protocol would need to agree on a common type name string out-of-band; without a standardized name they would compute different hashes and fail to interoperate even when carrying the same data. A companion registry of well-known `$transaction-data-type` names and their associated schemas — analogous to MIME types or ROS message type definitions — would close this gap. Whether such a registry should be part of the FSS standard itself or maintained as a separate companion document is an open question. A practical path toward such a registry is available: since user-defined data types can be specified in CDDL, existing code generation tools (such as `cddl-gen` for C/C++ and embedded targets, or the `cddl` crate for Rust) can generate serialization and deserialization codecs directly from a CDDL schema. Publishing a CDDL schema alongside the registered type name string would allow any FSS participant to independently generate a conformant codec, without requiring access to a specific implementation.
- **Dynamic topology.** The current standard treats topology as a deploy-time artefact. The `topology` message is published once when a simulation is deployed, and nodes and edges are fixed for the duration of the run. This does not address scenarios where the simulation structure changes at runtime: participants joining or leaving mid-run, edges being added or removed dynamically, or nodes being re-hosted from one participant to another (e.g., for fault-tolerance or load-balancing). Supporting dynamic topology would require standardizing how participants discover topology changes, how existing participants respond to them, and how assignment is updated without disrupting an ongoing simulation. Whether dynamic topology should be addressed in a future revision of this standard, and what constraints it would impose on the message bus and adapter implementations, is an open question.
- **Event and transaction-triggered synchronization.** The current `time` policy is time-triggered: participants advance collectively to the next `next_sync_time_sec` barrier. This does not address scenarios where a transaction must be consumed by a peer *before* any simulated time advances, for example, an output produced at time T that triggers a re-evaluation at the receiving participant also at time T, without incrementing the simulation time. This is the distributed analogue of the delta-cycle concept used in discrete-event kernels, where multiple rounds of signal propagation occur at the same simulated time before time actually advances. Supporting event or transaction-triggered synchronization would allow FSS to cover a broader class of simulation models — including event-driven, discrete-event, and clocked-digital scenarios — that currently require workarounds at the adapter level. Whether this should be addressed through an extension to the `time` policy, a new policy, or a convention on top of the existing transaction schema is an open question.
- **Timeout and failure detection.** The current standard leaves the timing of the messages itself entirely implementation-defined: how long a configuration authority waits for a named participant to appear before publishing `resolution: "unresolved"`, and how quickly a mid-run participant disappearance is detected and acted upon. Both situations require a timeout mechanism — one for the resolution phase (waiting for expected participants), and one for the runtime phase (detecting unresponsive or crashed participants). Without a standardized timeout model, independently-built implementations may behave inconsistently under failure conditions. Whether a future revision should define a mandatory timeout schema, a heartbeat convention, or a liveliness signalling mechanism is an open question.
- **Pass-by-value overhead and zero-copy support.** The message envelope (see 3.2) is inherently pass-by-value: `payload` and `transaction` data are encoded and copied into the message on publish, and decoded and copied out again on receipt. For small, low-frequency signals this cost is negligible, but for large or high-frequency data (e.g., bulk sensor arrays, image or video frames, large matrices) the copy overhead may become a real performance bottleneck, particularly between participants collocated on the same host or within the same memory space. Supporting a pass-by-reference, zero-copy alternative would require standardizing how a reference to out-of-band data is carried in an otherwise schema-based, self-describing message, and how that reference is resolved by a receiver that may or may not share memory with the sender. Whether this should be addressed through a dedicated reference type in `$transaction-data-type`, a transport-level capability negotiated out-of-band (e.g., shared-memory segments or Zenoh's own zero-copy shared-memory transport), or left entirely to adapter-level optimization outside the standard, is an open question.

---

# Part B — Proof-of-Concept definition

*Everything in this part defines the proof-of-concept, to validate the standardized schemas specified in Part A, and to confirm these schemas are sufficient and practical. Specific technologies, for example a graph-editing user interface and a pub/sub transport, are named here deliberately, and only here. None of these choices are part of the standard. The simulation backend is represented as a generic placeholder implemented in Node.JS, deliberately decoupled from any specific simulation kernel, so that the proof-of-concept validates the FSS schema definitions themselves.*

---

## 13. Proof-of-concept overview

This section maps the abstract simulation view and simulation node roles defined in Part A onto a concrete technology. This proof-of-concept applies an ordinary client-server architecture to realize them, the same split most application software engineers already know as "frontend" and "backend": the simulation view is implemented as a client, frontend application using Svelte Flow. The simulation node is implemented as a generic simulation backend — a Node.JS process acting as a placeholder for any simulation environment. The message bus connecting the simulation view and simulation backend is implemented using Zenoh. Figure 1 shows the diagram of the proof-of-concept implementation.

*Figure 1. The proof-of-concept implementation showing the frontend (Svelte Flow), simulation backend (Node.JS) and message bus (Zenoh).*

```
┌────────────────────────┐         ┌───────────────────────┐         ┌────────────────────────┐
│    Svelte Flow (UI)    │   FSS   │   Zenoh message bus   │   FSS   │  Simulation backend(s) │ ┐
│                        │◄───────►│   (over WebSocket)    │◄───────►│  (Node.JS placeholder) │ │
│  - topology authoring  │         │  - distribute policies│         │ - shares capabilities  │ │
│  - telemetry dashboard │         │  - manages QoS        │         │ - publishes phases     │ │
└────────────────────────┘         └───────────────────────┘         └────────────────────────┘ │ 
                                                                       └────────────────────────┘
```

**Svelte Flow** is a web-based frontend application that renders the topology graph, lets the user author and edit nodes and edges, and renders live state arriving over subscriptions. It never computes instance assignment, never decides timing, and never holds simulation state that isn't also reconstructible from the message bus alone (see chapter 2). Internally, it stores the standardized topology/assignment fields (see 6.1) as plain reactive node data, shown in Example 1:

*Example 1. How the Svelte Flow UI stores the standardized topology/assignment fields locally.*

```js
node.data = {
  instance: null,                // explicit override — null means "let it auto-resolve"
  resolvedParticipant: "modem0",  // populated from an assignment message, read-only in the UI
  resolution: "auto"             // "explicit" | "auto" | "unresolved" | "delegate"
}
```

**Zenoh** is the transport binding chosen for this proof-of-concept. It carries every policy (see chapter 3) on a single shared key (see chapter 15). Because web-browsers cannot open native Zenoh transport, the Svelte Flow application connects via `zenoh-ts` over WebSocket to a `zenoh-bridge-remote-api` instance, a statically-linked `zenohd` with the remote-api plugin built in.

**Simulation backends** are implemented as Node.JS processes in this proof-of-concept. Each backend hosts one topology node, advertises capability, subscribes to the policy bus, publishes phase announcements and telemetry, and participates in time synchronization — all in schema-conformant form. The Node.JS implementation is deliberately generic: it does not model any specific simulation kernel, but instead validates that the FSS schemas are sufficient and practical for any simulation environment to implement. Adapter-specific integration with existing simulation standards (FMI3, SMP2, SystemC, etc.) is described in the interoperability assessments in the appendices, not in this proof-of-concept.

Table 15 summarizes the technology choices.

*Table 15. Selected technologies for the Proof-of-concept.*

| Task | Selected technology | Motivation |
|---|---|---|
| Transport and addressing | Zenoh | Efficient and versatile publisher/subscriber bus |
| Wire encoding | JSON (control plane) / CBOR (transaction data) | Topology and control not frequently sent; binary format for high-frequency transaction messages |
| Simulation backend | Node.JS | Generic, lightweight placeholder validating the FSS schemas independent of any specific simulation kernel |
| Topology authoring and telemetry | Svelte Flow | Web-based UI / graph editor supporting annotation of telemetry information |
| Configuration authority | Zenoh | Zenoh's queryable pattern used to implement decentralized bidding |
| Capability/presence propagation | Zenoh | Using Zenoh liveliness tokens |

---

## 14. Message encoding and policy examples

### 14.1 Message encoding

Every message published on the bus is carried as a `message` envelope (see chapter 3), with the policy payload encoded in the body. The proof-of-concept implementation uses JSON for topology, capability, assignment, phase, control, and telemetry (low-frequency, debuggability matters) and CBOR for edge transactions (high-frequency, compactness matters). A different implementation may choose differently as long as the same fields and semantics survive the round trip. The wire encoding is application-defined (see 2.1).

A conformant `message` envelope carrying a topology policy in JSON therefore looks like:

*Example 2. A `message` envelope carrying a topology policy, encoded as JSON.*

```json
{
  "policy": "fss/policy/topology/v1",
  "qos": {
    "priority": "fss/qos/priority/data"
  },
  "payload": { ... }
}
```

where `payload` contains the policy-specific content shown in the examples below.

### 14.2 Policy examples

Concretely, an instance of each Part A schema looks like this once encoded and sent over the message bus as JSON (Examples 3–11; the `transaction` instance is shown in JSON for readability, even though this implementation actually carries it as CBOR binary message).

**Topology** (`topology`): On receiving a `topology` message, each simulation backend instantiates its local model by mapping `node.type` to a factory key and initialising with `node.params`. Edges are registered as active connections between participant endpoints. The simulation backend processes the topology message and prepares its internal state before proceeding to the elaboration phase. Some simulation kernels (such as SystemC) fix their module hierarchy at elaboration time and require a full restart of the simulator process to apply any topology change; other kernels may support dynamic reconfiguration. This is a constraint of the specific simulation kernel, not of the topology schema itself, which is designed to support incremental deploys regardless of which simulation backend consumes it.

*Example 3. A topology message encoded as JSON.*

```json
{
  "id": "graph-7",
  "nodes": [
    {
      "id": "n1",
      "type": "cpu",
      "instance": null,
      "params": {}
    },
    {
      "id": "n2",
      "type": "modem",
      "instance": "modem0",
      "params": {}
    }
  ],
  "edges": [
    {
      "id": "e17",
      "initiator": "n1",
      "initiatorHandle": "ahb",
      "target": "n2",
      "targetHandle": "ahb",
      "quantum": 4e-9
    }
  ]
}
```

**Capability** (`capability`): Each participant advertises its type and port interfaces independently of the topology. The `initiatorHandle` and `targetHandle` values in Example 3 (both `"ahb"`) correspond exactly to the port name declared in the `interfaces` list of each capability below: the `cpu` participant declares `"ahb"` as an initiator port, and the `modem` participant declares `"ahb"` as a target port, both with `"tlm/dt/generic-payload"` as the mandatory port data type. This illustrates pre-validation of topology edges against declared port interfaces at authoring time.

*Example 4. Capability message for the cpu participant.*

```json
{
  "participant_id": "cpu0",
  "participant_type": "cpu",
  "interfaces": [
    { 
      "name": "ahb",
      "type": "fss/porttype/initiator",
      "data_type": "tlm/dt/generic-payload"
    }
  ],
  "attributes": {},
  "priority": 1
}
```

*Example 5. Capability message modem participant.*

```json
{
  "participant_id": "modem0",
  "participant_type": "modem",
  "interfaces": [
    {
      "name": "ahb",
      "type": "fss/porttype/target",
      "data_type": "tlm/dt/generic-payload"
    }
  ],
  "attributes": {},
  "priority": 1
}
```

**Assignment** (`assignment`): The message below resolves topology node `n1` to participant `cpu0`, the published outcome of the instance-resolution process described in chapter 6.

*Example 6. An assignment message encoded as JSON.*

```json
{
  "node_id": "n1",
  "participant_id": "cpu0",
  "resolution": "auto"
}
```

**Time advancement** (`time`): The message below is `cpu0`'s announcement of its next synchronization point at 185.2 µs, the value peers use to safely advance simulated time together (see chapter 7).

*Example 7. A time advancement message encoded as JSON.*

```json
{
  "participant_id": "cpu0",
  "next_sync_time_sec": 185.2e-6
}
```

**Edge transaction** (`transaction`): The message below carries a single scalar value across edge `e17`, identified by its canonical `$transaction-data-type` (see chapter 8).

*Example 8. An edge transaction message, shown as JSON for readability (carried as CBOR on the wire in this implementation).*

```json
{
  "edge_id": "e17",
  "data_type": "fss/dt/uint16",
  "data": 1024
}
```

**Phase** (`phase`): The message below announces that participant `cpu0` has reached `end_of_elaboration` and is ready to proceed; `gating: true` marks this as a rendezvous point peers should wait on (see 9.4).

*Example 9. A phase message encoded as JSON.*

```json
{
  "participant_id": "cpu0",
  "phase": "fss/phase/end_of_elaboration",
  "index": 300,
  "ready": true,
  "gating": true
}
```

**Control** (`control`): The message below requests that the run pause — intent published on the bus rather than a command directed at any specific node (see chapter 10).

*Example 10. A control message encoded as JSON.*

```json
{
  "topology_id": "graph-7",
  "request_id": "req-9",
  "command": "fss/command/pause"
}
```

**Telemetry** (`telemetry`): The message below reports `modem0`'s current run state, active edges, and simulated time, purely for observability (see chapter 11).

*Example 11. A telemetry message encoded as JSON.*

```json
{
  "participant_id": "modem0",
  "data_type": "fss/telemetry/default",
  "data": {
    "run_state": "fss/runstate/running",
    "active_edge_ids": ["e17"],
    "wall_clock_epoch_ms": 1772035200123,
    "sim_time_sec": 1.842e-4,
    "next_sync_time_sec": 185.2e-6
  }
}
```

---

## 15. Transport and configuration

### 15.1 Transport keyspace & QoS

With the `message` envelope (see chapter 3) carrying the `policy` field explicitly, this transport binding uses a single generic Zenoh key for all policy traffic. The policy type is discriminated from the envelope content, not from the key. A different transport binding (MQTT, a plain WebSocket relay, a serial line) could follow the same principle: one channel, discrimination by envelope.

Every key below lives under the `fss/` prefix. A fixed namespace root is chosen so this transport binding's keys are trivially distinguishable from anything else that might share the same Zenoh router. `<scope>` is an application-chosen name; any string the deploying implementation finds convenient, such as the topology's own `id`, a deploy-time UUID, etc. The only requirement is that all messages belonging to the same simulation run share the same `<scope>`: a subscriber can then isolate the traffic for that specific run by subscribing to `fss/<scope>/**`.

An application may additionally publish each policy under a dedicated key (e.g., `fss/<scope>/topology`, `fss/<scope>/transaction/<edge_id>`) alongside the generic key, to allow Zenoh subscribers to pre-filter traffic at the transport level without parsing the envelope. This is an application-level optimisation, not a requirement of this binding. Table 16 shows the Zenoh key expressions for the different features.

*Table 16. Features mapped on Zenoh key expressions.*

| Feature | Key | Description |
|---|---|---|
| Policy | `fss/<scope>` | Announce policy. Application may override per-policy if using dedicated keys. |
| Validation | `fss/<scope>/validate` | Pre-deploy validation (queryable); result must not get lost. |
| Backend presence | `fss/<scope>/liveliness/<participant_id>` | Deployment-level backend presence. Presence-driven, not value-driven. |
| Bidding | `fss/<scope>/bid/<node_id>` | Decentralized bidding as chosen configuration mechanism (see 15.2). Queryable, must not get lost. |

The `qos` object on the `message` envelope (see 3.2) maps directly onto Zenoh's own QoS mechanism for this binding: `priority` onto Zenoh's `Priority`, `reliability` onto Zenoh's `Reliability`, and `congestion-control` onto Zenoh's `CongestionControl`. A publisher that omits `qos` relies on the schema-level defaults (see 3.2); this binding applies no additional defaults of its own.

### 15.2 Message encoding and decoding

Zenoh natively supports the `Encoding` metadata field on every publication, allowing publishers to declare the wire encoding (e.g., `application/json`, `application/cbor`) alongside the payload. A subscriber receives this encoding tag as part of the Zenoh message metadata, independently of the payload bytes, resolving the bootstrapping dependency described in section 3.4 without any framing prefix or fixed-encoding constraint. This proof-of-concept implementation therefore supports mixed-encoding deployments on the same Zenoh channel: one participant may publish in JSON while another publishes in CBOR, and each subscriber uses the `Encoding` field to select the correct decoder before reading the `message` envelope.

### 15.3 Configuration authority

Section 2.6 deliberately leaves *how* a node's instance gets resolved as implementation-defined. A dedicated service, an elected leader, or decentralized bidding are all equally conformant. The proof-of-concept implementation uses decentralized bidding, since it needs no additional component beyond the simulation nodes already in the run, consistent with orchestration being implementation-defined (see 2.7). The mechanism uses Zenoh's queryable pattern and the `fss/<scope>/bid/<node_id>` key.

For every topology node without an explicit `instance` override, once it's known which simulation nodes have advertised matching `capability` for that node's `type`:

1. A query is issued on `fss/<scope>/bid/<node_id>`, by whichever simulation node deploys first and notices the unresolved node, or by the authoring simulation view itself; either is fine, since issuing a query is a request, not a decision.
2. Only simulation nodes that actually advertised that `type` respond at all. A node that can't host it simply doesn't reply.
3. Each responding node replies with its `attributes` (already part of the capability schema, see chapter 5) as its bid.
4. The simulation node best matching the required attributes wins, and — critically — publishes the `assignment` message itself. No third party computes or announces the result on its behalf.

Example 12 traces this sequence concretely for one node.

*Example 12. The decentralized bidding query/reply/publish sequence resolving one node's instance.*

```
query  fss/<scope>/bid/n1
reply  cpu0:   { participant_type: "cpu", realtime: false }
reply  cpu1:   { participant_type: "cpu", realtime: true }   ← best match
                                    cpu1 now publishes:
publish fss/<scope>
        { node_id: "n1", participant_id: "cpu1", resolution: "auto" }
```

This satisfies the requirement described in section 2.6: a conformant `assignment` message eventually appears, while keeping the decision entirely among the simulation nodes themselves, never in the simulation view or any standalone service. A different deployment is free to swap in a dedicated configuration service or an elected leader instead; nothing here narrows what Part A already permits, this is one way of satisfying it concretely.

---

## 16. Time synchronization and advancement

The proof-of-concept implementation uses a conservative lock-step barrier: each simulation backend may freely advance up to its own next scheduled synchronization boundary, then blocks until every other backend has published a `next_sync_time_sec` at least that large, decentralized, with no coordinator required.

The delivery-ordering requirement (see 7.2) is satisfied using Zenoh's per-publisher ordering guarantee on a reliable session: a single backend process publishes both its `transaction` messages and its own `time` advancement announcements, and Zenoh preserves send order as delivery order from one publisher to any given subscriber. Every published `transaction` for the current synchronization round must be handed to the transport *before* the corresponding `time` advancement announcement — a program-order property within one backend process, not a network round trip or a latency margin.

The synchronization loop in the Node.JS simulation backend follows this pattern, shown in Example 13.

*Example 13. The time synchronization loop in the Node.JS simulation backend.*

```js
async function simulationLoop(edgeId, quantum) {
  let simTime = 0;
  while (running) {
    // 1. Publish any pending transactions for this synchronization window
    await publishPendingTransactions(edgeId, simTime);
    // 2. Announce next synchronization time
    await publishTimeAdvancement(simTime + quantum);
    // 3. Wait until all peers have cleared at least this time
    await waitForTimeBarrier(simTime + quantum);
    simTime += quantum;
  }
}
```

The `waitForTimeBarrier` function subscribes to incoming `time` policy messages and resolves once the minimum `next_sync_time_sec` across all known participants meets or exceeds the requested barrier. Any simulation kernel — SystemC, FMI3, SMP2, or other — would implement an equivalent mechanism appropriate to its own runtime, while emitting and consuming the same FSS `time` schema.

---

## 17. Phasing announcements

A simulation backend publishes a `phase` message whenever it enters a new phase, using the `publish_phase` function. Each announcement carries the canonical `$phase-type` value and its corresponding `index` (see 9.3), a `ready` flag set to `true` once the backend has completed the work for that phase, and a `gating` flag indicating whether peers should treat this phase as a rendezvous point worth waiting on (see 9.4). The `wait_for_phase_quorum` function blocks until every other node currently part of the run has published `ready: true` for a given phase, implementing the rendezvous described in section 9.4.

The Node.JS simulation backend publishes phases at each lifecycle transition, shown in Example 14.

*Example 14. Publishing phase announcements from a simulation backend.*

```js
async function runSimulationBackend(participantId, nodeId) {
  // Construction: topology received, local model being created
  await publishPhase(participantId, nodeId, "fss/phase/construction", 1, true, false);

  // Elaboration: hierarchy and connections being established
  await publishPhase(participantId, nodeId, "fss/phase/elaboration", 100, true, false);
  await publishPhase(participantId, nodeId, "fss/phase/before_end_of_elaboration", 200, true, false);
  await publishPhase(participantId, nodeId, "fss/phase/end_of_elaboration", 300, true, true);

  // Wait until all peers have completed elaboration before proceeding
  await waitForPhaseQuorum("fss/phase/end_of_elaboration", 300);

  await publishPhase(participantId, nodeId, "fss/phase/start_of_simulation", 400, true, true);

  // Wait until all peers are ready to start before beginning simulation
  await waitForPhaseQuorum("fss/phase/start_of_simulation", 400);

  await publishPhase(participantId, nodeId, "fss/phase/simulation", 500, true, false);
  await simulationLoop();

  await publishPhase(participantId, nodeId, "fss/phase/end_of_simulation", 600, true, true);
  await waitForPhaseQuorum("fss/phase/end_of_simulation", 600);

  await publishPhase(participantId, nodeId, "fss/phase/destruction", 800, true, false);
}
```

The three hard rendezvous points (see 9.4) are `end_of_elaboration`, `start_of_simulation`, and `end_of_simulation`, each published with `gating: true`: `waitForPhaseQuorum` is called at each before advancing. The `simulation` phase is published with `gating: false` — consistent with section 9.4 guidance that it is typically observed rather than synchronized. `pause` and `resume` have no phase transition to gate at all; only a `run_state` change is visible (see 10.2). Any simulation kernel would implement the same `publish_phase` / `waitForPhaseQuorum` contract using its own threading or async mechanism, while emitting the same FSS `phase` schema, shown in Example 15.

*Example 15. The `waitForPhaseQuorum` function waiting until all expected participants are ready.*

```js
async function waitForPhaseQuorum(phase, index) {
  // Collects incoming phase messages from all known participants.
  // Resolves once every expected participant has published ready: true
  // for the given phase and index.
  return new Promise((resolve) => {
    const subscriber = session.declareSubscriber(policyKey, (sample) => {
      const msg = decode(sample.payload);
      if (msg.policy !== "fss/policy/phase/v1") return;
      const p = msg.payload;
      if (p.phase === phase && p.index === index && p.ready) {
        quorum.add(p.participant_id);
        if (quorum.size >= expectedParticipants.size) {
          subscriber.undeclare();
          resolve();
        }
      }
    });
  });
}
```

## 18. Telemetry user interface

### 18.1 Introduction

Telemetry uses the same envelope pattern as the transaction policy: a `telemetry` message carries `participant_id`, `data_type`, and `data`, where `data_type` identifies the observability domain and `data` carries the domain payload (see 11.3). The canonical domain `"fss/telemetry/default"` carries the standard self-reported status fields. Telemetry messages travel on the same generic `fss/<scope>` key as all other policies (see chapter 15); a subscriber first filters on `policy: "fss/policy/telemetry/v1"` in the `message` envelope, then checks `data_type` within the payload to select the appropriate decoder.

### 18.2 Rendering telemetry in the simulation view

A `telemetry` message is keyed per `participant_id` (chapter 11), not per topology node, as several nodes can share one participant. Svelte Flow already tracks, per node, which participant it resolved to (the `resolvedParticipant` field shown in Example 1), so the natural place to land an incoming sample is directly on the matching node's own `data`, using Svelte Flow's own update path rather than a separate store the graph knows nothing about.

Since every telemetry message carries `data_type` and `data` (see 11.3), the subscriber checks `data_type` first — filtering out application-defined domains it does not understand — then overwrites the matching node's `data.telemetry` with the incoming sample's `data` payload, rather than merging fragments from several messages together.

Example 16 shows this: a subscription module that, on each incoming sample, finds every node currently resolved to that `participant_id` and calls Svelte Flow's `updateNodeData` on it directly, replacing the node's existing `data.telemetry` with the new sample's payload; and a custom node component, registered the normal Svelte Flow way via `nodeTypes`, that renders whatever lands in its own `data.telemetry`.

*Example 16. Subscribing to telemetry over `zenoh-ts` and updating the matching node's data via Svelte Flow's own update path.*

```ts
// telemetry.ts — one subscription per run
import { Session, KeyExpr } from "@eclipse-zenoh/zenoh-ts";
import type { Node } from "@xyflow/svelte";

export async function subscribeTelemetry(
  session: Session,
  scope: string,
  getNodes: () => Node[],
  updateNodeData: (id: string, data: Record<string, unknown>) => void,
) {
  const keyExpr = new KeyExpr(`fss/${scope}`);
  await session.declareSubscriber(keyExpr, (sample) => {
    const msg = JSON.parse(new TextDecoder().decode(sample.payload));
    if (msg.policy !== "fss/policy/telemetry/v1") return;          // not a telemetry message
    if (msg.payload.data_type !== "fss/telemetry/default") return; // unknown domain; ignore in this UI

    for (const node of getNodes()) {
      if (node.data.resolvedParticipant === msg.payload.participant_id) {
        updateNodeData(node.id, { telemetry: msg.payload.data });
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
  import type { Session } from "@eclipse-zenoh/zenoh-ts";

  let { session, scope }: { session: Session; scope: string } = $props();

  let nodes = $state.raw<Node[]>(initialNodes);
  const { updateNodeData } = useSvelteFlow();
  const nodeTypes = { simNode: SimNode };

  subscribeTelemetry(session, scope, () => nodes, updateNodeData);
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
    {data.telemetry.run_state.replace("fss/runstate/", "")}
    · t={data.telemetry.sim_time_sec.toFixed(3)}s
  </span>
{/if}
```

Nothing here is standardized; the `telemetry` field's shape inside `data`, the badge, and the lookup by resolved participant are all implementation choices. What is fixed is only what the subscriber receives: a conformant `telemetry` message, decodable the same way regardless of which simulation view subscribes to it.

---

## 19. Implementation roadmap

Each standardized artifact should, by the end of its phase, be specified independently of this implementation's specific choices, with a worked example showing at least one alternative binding (e.g., the same `transaction` message carried over MQTT instead of Zenoh) to validate that the schema itself, not the binding, is what makes it usable.

Table 17 lays out a phased path from a first draft of each schema to a fully conformant, tested implementation.

*Table 17. The phased implementation roadmap, mapping standardized artifacts to implementation work.*

| Phase | Scope | Work Product | Implementation work |
|---|---|---|---|
| 1 | Single backend, one-way telemetry | `telemetry` (draft) | Zenoh wiring; Svelte Flow UI renders live telemetry info |
| 2 | User-authored graph, single backend | `topology` (draft) | Factory-based graph builder; simulation backend instantiation and phasing |
| 3 | Multi-node, static top-down instance assignment | `topology-node.instance` field finalized; `phase` (draft) | Per-participant subgraph split; boundary-edge identification; cross-node elaboration/start_of_simulation rendezvous |
| 4 | Dynamic, capability-driven instance assignment | `capability`, `assignment` | Configuration authority; liveliness-based capability propagation; each simulation node derives peer `participant_id` values by joining `topology` and `assignment` streams locally |
| 5 | Coordinated run control | `control`; `phase` finalized | Start/pause/resume/stop requests resolved across nodes via `waitForPhaseQuorum` |
| 6 | Distributed time synchronization | `time`, `quantum` semantics | Lock-step algorithm; `waitForTimeBarrier` implementation |
| 7 | Edge transaction routing | `transaction` | Publish transactions with `data_type` and CBOR-encoded `data`; subscribe and decode on receiving backend |
| 8 | Telemetry and monitoring | `telemetry` finalized | Heartbeats; presence-derived counts |
| 9 | Real-engine validation | Adapter for a specific simulation engine | Implement an adapter binding the FSS schemas to a real simulation engine (e.g., one of the engines assessed in Appendices C–H), validating the schema against actual engine semantics |
| 10 | Conformance testing | Initial regression test suite | CI/CD flow validating the adapter(s) built in phase 9 against the standardized schemas; groundwork for independently-built adapters to validate compliance without a reference implementation |

---

## 20. Open issues / Discussion topics

- **Re-elaboration cost.** Some simulation kernels fix their internal structure at elaboration time, meaning any topology change requires a full restart of the affected participant's simulation process. This could become a real friction point for interactive editing workflows (see chapter 14), specific to the simulation kernel choice rather than to the topology schema itself.
- **Delivery-ordering enforcement.** The proof-of-concept implementation relies on a single backend's `transaction` and `time` messages being delivered to any given peer in publish order (see chapter 16). That holds for a per-publisher reliable Zenoh session; a future transport binding that load-balances messages across multiple paths, or otherwise doesn't preserve per-sender ordering, would need an explicit flush/acknowledgment step added before publishing a `time` advancement announcement.

---

## Appendix A — Standardized schema catalog

Table 18 lists every standardized CDDL rule name for each policy.

*Table 18. The catalog of CDDL rule names for each policy, the purpose, and the associated `$policy-type` wire value.*

| CDDL rule name (Schema) | Purpose | `$policy-type` wire value |
|---|---|---|
| `message` | Standardized envelope for every FSS message; carries the policy type, priority, and payload | — |
| `topology` | Deployed graph: nodes, edges, params, instance overrides | `"fss/policy/topology/v1"` |
| `capability` | Hostable types, capability attributes, and priority advertised by a participant | `"fss/policy/capability/v1"` |
| `assignment` | The resolved instance assignment of a graph node onto a simulation node | `"fss/policy/assignment/v1"` |
| `time` | Next-scheduled-synchronization-time announcement | `"fss/policy/time/v1"` |
| `transaction` | Edge transaction envelope | `"fss/policy/transaction/v1"` |
| `phase` | Milestone readiness announcement | `"fss/policy/phase/v1"` |
| `control` | Request to start, pause, resume, or stop a run | `"fss/policy/control/v1"` |
| `telemetry` | Self-reported observability status of each simulation node (run state, hosted nodes/edges, simulated and wall-clock time) | `"fss/policy/telemetry/v1"` |

This catalog is the concrete artifact proposed for contribution to the Federated Simulation Standard. Each schema is intended to be implementable independently of any particular implementation.

Table 18 maps each canonical `$policy-type` wire value to the CDDL rule that validates its `payload`. The `$policy-type` string is carried in the `message` envelope on the bus; the CDDL rule name is a local identifier within the specification. The two namespaces are deliberately independent — CDDL rule names are concise identifiers for schema validation, while `$policy-type` values follow a hierarchical `fss/policy/<name>/<version>` naming convention for wire-level discrimination (see 3.2 and 3.3). The `<version>` segment has been added to support the evolution of schema updates in future definitions of the FSS standard; the current value is `v1` as reflected in the CDDL definitions above.

This consolidated CDDLspecification is given in Schema definition 12. This is a machine-processable artifact: it can be fed directly to a CDDL validator (e.g., the `cddl` reference tool) to check a candidate message against the standard, rather than read as documentation alone.

*Schema definition 12. The complete CDDL specification of FSS.*

```cddl
; --- Message envelope ---

message = {
  policy: $policy-type,
  ? qos: qos,
  payload: any,
}

qos = {
  ? priority:           $priority-type           .default "fss/qos/priority/data",
  ? reliability:        $reliability-type        .default "fss/qos/reliability/best-effort",
  ? congestion-control: $congestion-control-type .default "fss/qos/congestion/drop",
}

; --- Policy schemas ---

topology = {
  id: tstr,
  nodes: [* topology-node],
  edges: [* topology-edge],
}

capability = {
  participant_id: tstr,
  participant_type: tstr,
  ? interfaces: [* port],
  attributes: { * tstr => any },
  priority: uint,
}

port = {
  name: tstr,
  type: $port-type,
  data_type: $transaction-data-type,
}

assignment = {
  node_id: tstr,
  participant_id: tstr / null,
  resolution: "explicit" / "auto" / "unresolved" / "delegate",
}

time = {
  participant_id: tstr,
  next_sync_time_sec: float64,
}

transaction = {
  edge_id: tstr,
  data_type: $transaction-data-type,
  data: $transaction-data,
}

phase = {
  participant_id: tstr,
  phase: $phase-type,
  index: uint,
  ready: bool,
  gating: bool,
}

control = {
  topology_id: tstr,
  request_id: tstr,
  command: $command-type,
}

telemetry = {
  participant_id: tstr,
  data_type: $telemetry-data-type,
  data: $telemetry-data,
}

; --- Supporting rules ---

$run-state-type /= "fss/runstate/initializing" /
                   "fss/runstate/running"      /
                   "fss/runstate/paused"       /
                   "fss/runstate/stopped"      / 
                   "fss/runstate/error"

$port-type /= "fss/porttype/initiator" /
              "fss/porttype/target"

$command-type /= "fss/command/start"  /
                 "fss/command/pause"  /
                 "fss/command/resume" /
                 "fss/command/stop"

$policy-type /= "fss/policy/topology/v1"    /
                "fss/policy/capability/v1"  /
                "fss/policy/assignment/v1"  /
                "fss/policy/time/v1"        /
                "fss/policy/transaction/v1" /
                "fss/policy/control/v1"     /
                "fss/policy/phase/v1"       /
                "fss/policy/telemetry/v1"

$priority-type /= "fss/qos/priority/realtime"         /
                  "fss/qos/priority/interactive-high" /
                  "fss/qos/priority/interactive-low"  /
                  "fss/qos/priority/data-high"        /
                  "fss/qos/priority/data"             /
                  "fss/qos/priority/data-low"         /
                  "fss/qos/priority/background"

$reliability-type /= "fss/qos/reliability/best-effort" /
                     "fss/qos/reliability/reliable"

$congestion-control-type /= "fss/qos/congestion/drop" /
                            "fss/qos/congestion/block"

$phase-type /= "fss/phase/construction"              /
               "fss/phase/elaboration"               /
               "fss/phase/before_end_of_elaboration" /
               "fss/phase/end_of_elaboration"        /
               "fss/phase/start_of_simulation"       /
               "fss/phase/simulation"                /
               "fss/phase/end_of_simulation"         /
               "fss/phase/cleanup"                   /
               "fss/phase/destruction"

topology-node = {
  id: tstr,
  type: tstr,
  instance: tstr / null,
  ? params: { * tstr => any },
  ? graph_id: tstr,
}

topology-edge = {
  id: tstr,
  initiator: tstr,
  initiatorHandle: tstr,
  target: tstr,
  targetHandle: tstr,
  quantum: float64,
  ? imp: tstr,
}

; Transaction data_type values and the shape `data` takes for each (see 8.3).

$transaction-data-type /= "fss/dt/bool" / "fss/dt/int8" / "fss/dt/int16" /
                          "fss/dt/int32" / "fss/dt/int64" / "fss/dt/uint8" /
                          "fss/dt/uint16" / "fss/dt/uint32" / "fss/dt/uint64" /
                          "fss/dt/float32" / "fss/dt/float64" / "fss/dt/bytes"

int8   = -128..127
int16  = -32768..32767
int32  = -2147483648..2147483647
int64  = -9223372036854775808..9223372036854775807
uint8  = 0..255
uint16 = 0..65535
uint32 = 0..4294967295
uint64 = 0..18446744073709551615

$transaction-data /= bool / int8 / int16 / int32 / int64 /
                     uint8 / uint16 / uint32 / uint64 /
                     float32 / float64 / bstr

; Standardized telemetry data_type value

$telemetry-data-type /= "fss/telemetry/default"

telemetry-default = {
  run_state: $run-state-type,
  active_edge_ids: [* tstr],
  wall_clock_epoch_ms: uint,
  sim_time_sec: float64,
  next_sync_time_sec: float64,
}

$telemetry-data /= telemetry-default
```

---

## Appendix B — Glossary of abbreviations, acronyms, terms and terminology

### B.1 Abbreviations and acronyms

Table 19 covers the abbreviations and acronyms introduced in this document. Where applicable, the originating standard defining the acronym is listed.

*Table 19. Acronyms used throughout this document.*

| Acronym | Full name |
|---|---|
| API | Application Programming Interface |
| CAN | Controller Area Network (ISO 11898) |
| CBOR | Concise Binary Object Representation (RFC 8949) |
| CDDL | Concise Data Definition Language (RFC 8610) |
| DCP | Distributed Co-Simulation Protocol (DCP 1.0) |
| ED247 | EUROCAE Document 247 (EUROCAE ED-247) |
| FMI | Functional Mock-up Interface (FMI 3.0) |
| FMU | Functional Mock-up Unit (FMI 3.0) |
| FNV | Fowler/Noll/Vo (RFC 9923) |
| FOM | Federation Object Model (IEEE 1516) |
| FSS | Federated Simulation Standard |
| HLA | High Level Architecture (IEEE 1516) |
| ICD | Interface Control Document (EUROCAE ED-247) |
| JSON | JavaScript Object Notation (RFC 8259) |
| LIN | Local Interconnect Network (ISO 17987) |
| LT | Loosely-Timed (IEEE 1666) |
| MIME | Multipurpose Internet Mail Extensions (RFC 2045) |
| MQTT | Message Queuing Telemetry Transport (RFC 9431) |
| OMT | Object Model Template (IEEE 1516)  |
| PDU | Protocol Data Unit (DCP 1.0) |
| QoS | Quality of Service |
| RTI | Run-Time Infrastructure (IEEE 1516)  |
| SMP2 | Simulation Modelling Platform version 2 (ECSS-E-ST-40-07C) |
| SoC | System-on-Chip                      |
| SOM | Simulation Object Model (IEEE 1516)  |
| TLM | Transaction-Level Modeling (IEEE 1666) |
| UI | User Interface |
| UUID | Universally Unique Identifier (RFC 9562) |
| VISTAS | Virtual Interoperable Simulation for Tests of Avionics Systems (EUROCAE ED-247) |

### B.2 Terms and terminology

Table 20 covers terminology introduced or given a specific meaning by this document.

*Table 20. The complete glossary of terms used throughout this document.*

| Term | Meaning |
|---|---|
| **Adapter** | The component that translates one edge's data between the standardized transaction schema on the message bus and a simulation node's own local representation: an egress half on the participant hosting the initiator node, an ingress half on the participant hosting the target. What varies per edge is only the data type and local binding; the envelope it exchanges is standardized (see 2.3). |
| **Assignment policy** | Schema describing a resolved instance assignment of a graph node onto a simulation node; the CDDL rule is named `assignment` (see 6.2). |
| **Asynchronous notification** | The IEEE 1666 mechanism for waking a SystemC process from outside the simulation kernel thread; required wherever a transport callback thread needs to hand off to a kernel-thread process. The method is named `async_notify()` (see chapters 16).  |
| **Attributes** | A free-form map of capability properties (`{ * tstr => any }`) a participant advertises alongside its hostable node types. Keys and values are application-defined; the configuration authority uses them when resolving a node's instance, with `priority` as the final tiebreaker. The content and matching logic are entirely application-specific (see chapter 5). |
| **Binding** | An implementation's mapping of an abstract policy onto a concrete transport, encoding, or simulation kernel API. Always implementation-specific, never standardized (see 2.1). |
| **Blocking transport call** | The TLM-2.0 LT blocking call used to carry a edge transaction within a process in the binding. The call is named `b_transport` (see chapter 17). |
| **Boundary node** | A reserved pseudo-node, `type: "boundary"`, present inside a nested graph referenced by a composite topology node (see 4.4). Carries no `participant_id`; its handle names mirror its parent composite node's handle names exactly, which is the entire mechanism correlating an external edge to wherever it actually connects internally. |
| **Capability policy** | Schema describing what node types, capability attributes, and priority a participant advertises; the CDDL rule is named `capability` (see chapter 5). |
| **Client-Server architecture** | The pattern applied by the proof-of-concept implementation to realize the simulation view and simulation node roles: the simulation view as client (frontend), the simulation node as participant (backend) (see chapter 13). |
| **Codec / edge-binding registry** | This implementation's per-type and per-edge lookup tables translating `transaction` wire fields into local SystemC port reads/writes (see chapter 17). |
| **Configuration authority** | Whatever mechanism — dedicated service, elected leader, or decentralized bidding protocol — computes and publishes assignments (see 2.6). |
| **Conformant (implementation)** | An implementation that correctly produces and/or consumes the standardized schemas (see 2.2 and Appendix A), regardless of which transport, simulation kernel, or user interface it uses. |
| **Control policy** | Schema for a request to start, pause, resume, or stop a federated simulation; the CDDL rule is named `control` (see 10.2). Authored as intent, never itself evidence that a transition occurred, which remains the role of the **Phase policy**. |
| **Data-type registry** | The standardized set of canonical `data_type` values (`bool`, `int8`…`uint64`, `float32`/`float64`, `bytes`) and the exact shape `data` takes for each, so any two conformant implementations agree on scalar payloads without private coordination. The CDDL socket type is named `$transaction-data-type` (see 8.3). |
| **Decision** | What will actually happen. Computed by a configuration authority from intent and capability, published as an assignment (see 2.6). |
| **Delegate** | An `assignment.resolution` value: a composite topology node (see 4.4) deliberately left without its own `participant_id`, because its nested children are individually assigned instead. Distinct from `"unresolved"`, which means no match was found rather than an intentional structural choice. |
| **Delivery-ordering guarantee** | The requirement that a simulation node's `time` advancement announcement for time T reach a peer no earlier than every `transaction` message that node published with an effective time at or before T. This — not a wall-clock latency margin — is what makes the time policy safe to use (see chapter 7). |
| **Edge transaction policy** | Schema for an edge transaction envelope exchanged between two simulation nodes; the CDDL rule is named `transaction` (see 8.2). |
| **Egress / ingress** | The two halves of an adapter (see 8.1) in the proof-of-concept implementation; one publishing on the initiator participant's side, one subscribing on the target participant's side (see chapter 17). |
| **Elaboration** | SystemC's structural build phase, completed before `sc_start()`; the module hierarchy is fixed once this phase ends, which is why a topology change requires a backend restart in the proof-of-concept implementation (see chapter 17). |
| **Federate** | HLA/IEEE 1516 term for an independently-developed simulation system participating in a distributed federation through the RTI. Conceptually equivalent to an FSS **simulation node**: both are independently-executing participants that exchange data through a shared infrastructure. |
| **Federated Simulation Standard** | Accellera standardization initiative defining a standardized messaging scheme based on policies — Topology, Capability, Assignment, Time advancement, Edge transaction, Phase, Control, and Telemetry — to enable distributed  simulation across independently developed simulation nodes. |
| **Generic payload** | TLM-2.0's transaction envelope, serialized to and from the `transaction` wire schema by this binding. The type is named `tlm_generic_payload` (see chapter 17). |
| **Graph ID** | The identifier for a model's own stable identity; the graph/topology itself, independent of how many times it's been run. It stays the same across redeploys that edit the same model. Carried as a topology message's own `id` field; a composite topology node (see 4.4) references another model's `id` via its own `graph_id` field; the same identity, addressed from the outside (see 4.2). |
| **Instance** | The topology-node field carrying an explicit request for a `participant_id` instance name. A user's intent for which participant should host a node, or `null` to let it auto-resolve. Named `instance` (see 4.2); always a request, never itself a decision, which is the role of **Assignment Policy**'s `participant_id` instead. |
| **Intent** | What the user wants. Authored by the simulation view and published once per deploy as a topology message (see chapter 4). |
| **Liveliness token** | A Zenoh primitive used to track presence; automatically withdrawn if the declaring process disconnects, used here for capability and presence propagation for backends (see chapter 15). |
| **Lookahead window** | The bounded look-ahead window a backend may simulate before checking in, also called quantum. `waitForTimeBarrier` is the implementation's class backing that window with the time advancement policy instead of a local simulation kernel (see chapter 16). |
| **Loosely-timed (LT)** | The TLM-2.0 coding style used by this binding; calls block the calling process only, via cooperative yield, not the simulation kernel or the participant as a whole (see chapter 16). |
| **Message bus** | The medium that transports the policies: every simulation node and simulation view connects to it, so publishers and subscribers can exchange information regardless of which binding realizes it (see 2.4). |
| **Message envelope** | The standardized envelope carried by every FSS message on the bus: a `policy` field identifying which policy type the message contains, a `payload` field carrying the policy's own schema content, and a `priority` field to guide QoS (see chapter 3). |
| **Orchestration** | Centralized control over instance assignment, timing, or routing decisions in a distributed simulation. One component deciding what the others should do. The standard does not prescribe which component, if any, plays this role; it is implementation-defined (see 2.7). What the standard does require is that a conformant `assignment` message eventually appears on the message bus, regardless of which mechanism produced it. |
| **Participant** | A simulation node that actively takes part in a federated simulation by hosting one or more topology nodes and publishing policies to the message bus. Identified by a `participant_id` in the capability, assignment, time, phase, and telemetry schemas. Technology-agnostic: a participant may run on a server, a desktop, an embedded device, or anywhere else a simulation engine can execute. |
| **Phase policy** | Schema for a simulation node's milestone announcement, used to coordinate construction and teardown; the CDDL rule is named `phase` (see 9.2). The outcome/observation counterpart to a **Control Policy** request. |
| **Policy** | One of the eight standardized concerns this document defines: Topology, Capability, Assignment, Time, Edge Transaction, Control, Phase, Telemetry. The conceptual contract (what it means, who produces/consumes it, when it's used), as distinct from its concrete CDDL **Schema**. Used as the umbrella term for "what Part A standardizes" (see 2.2, see 2.8). |
| **Quality of Service** | An optional structured field on the message envelope controlling transport delivery behaviour (see 3.1). Carries three sub-fields: `priority` (`$priority-type`), `reliability` (`$reliability-type`), and `congestion-control` (`$congestion-control-type`), each with standardized canonical values and application-specific extension via `/=`. If the `qos` object is omitted, all three fields take their defaults. |
| **Quantum** | The minimum simulated-time lookahead bound a topology policy mandates on a given edge, used by the synchronization algorithm to decide how far a node may advance, not a wall-clock network-latency margin. The field is named `quantum` (see 4.2, 6.2). |
| **Resolution status** | The state of a node's instance assignment: `explicit` (user-specified), `auto` (computed), `unresolved` (no match found), or `delegate` (composite node intentionally left unhosted; its nested children are individually assigned instead) (see chapter 6). |
| **Schema** | The concrete CDDL type definition for one **Policy**. The actual structure (field names, types, choices) that a conformant message must match. Reserved specifically for the CDDL artifact itself; the broader standardized concern it implements is the policy (see 2.1). |
| **Simulation node** | A simulation engine owning one subgraph of the deployed graph; builds, executes, and reports on its assigned subgraph (see 2.5). |
| **Simulation view** | The view onto the composed system (see 2.5). Authors intent and renders whatever the message bus carries back. |
| **Synchronization** | The coordination of simulated time across simulation nodes, standardized by the time policy (see chapter 7). The field is named `next_sync_time_sec`; the algorithm is implementation-defined. |
| **SystemC** | The discrete-event simulation kernel used as a participant in the proof-of-concept implementation. |
| **Telemetry** | What is currently happening. Published continuously by simulation nodes for any number of independent, purely observational subscribers (see chapter 11). |
| **Telemetry policy** | Schema for a simulation node's self-reported observability data, carried in the canonical `fss/telemetry/default` domain (`run_state`, `active_edge_ids`, `wall_clock_epoch_ms`, `sim_time_sec`, `next_sync_time_sec`), extensible via the `$telemetry-data-type`/`$telemetry-data` mechanism; the CDDL rule is named `telemetry` (see chapter 11). |
| **Time advancement policy** | Schema for a simulation node's announcement of its next possible point used for synchronization; the CDDL rule is named `time` (see 7.2). |
| **TLM-2.0** | Transaction-Level Modeling, the SystemC standard used to bind the edge transaction schema onto local C++ types (see chapter 16). |
| **Topology policy** | Schema describing the structure of a distributed simulation, defined as a deployable graph: nodes, edges, parameters, and instance overrides; the CDDL rule is named `topology` (see chapter 4). |
| **Transaction identifier** | The correlation identifier matching a `READ` command in an edge transaction to its eventual response. The field is named `txn_id` (see 8.2). |
| **Zenoh** | The pub/sub (and query) transport chosen for the proof-of-concept implementation (see chapters 13, 15).|

---

## Appendix C — Interoperability study: FSS and FMI3 (informative)

This appendix documents an initial assessment if FSS be used as the interoperability layer between simulation nodes implementing the FMI 3.0 standard and other independently-built simulation nodes.

### C.1 Introduction

FMI (Functional Mock-up Interface) is a standard maintained as a Modelica Association Project to facilitate model exchange and co-simulation interfaces between simulation tools and models across different physical domains. A model packaged according to the FMI standard is called a Functional Mock-up Unit (FMU): a self-contained, tool-independent binary that exposes a standardized C API for instantiation, configuration, time stepping, and variable exchange.

FMI 3.0 introduced additional capabilities over earlier versions: event modes and clocked variables for discrete-event behaviour, an intermediate update mode for tighter coupling, and the `fmi3Binary` variable type for structured binary payloads. The standard is widely adopted across automotive, aerospace, energy, and other engineering domains, making it a natural candidate for interoperability with FSS.

### C.2 Mapping FMI3 concepts onto FSS

**Topology**: An FMU node appears as a `topology-node` with `type: "fmi3/cosim"` (or a more specific variant), with `params` carrying the FMU file path and instantiation parameters. Each FMU variable exposed as an inter-model connection maps to a `topology-edge`. No schema extensions are required.

**Capability**: The FMI3 participant advertises its type via `participant_type: "fmi3/cosim"` (or a more specific variant), with `attributes` carrying FMI3-specific metadata such as `{ "fmi_version": "3.0", "canHandleVariableCommunicationStepSize": true }`. Since each participant hosts exactly one FMU instance, `participant_type` directly identifies the FMU type. No FSS schema extensions are required.

**Assignment**: FMI3 has no native concept of which simulation environment hosts which FMU instance. The FMI importer instantiates FMUs directly. In an FSS federation, the `assignment` policy records which FSS participant is hosting each FMU node, providing a standardized, observable record of instance assignment that FMI3 itself does not expose.

**Time advancement**: FMI3's `communicationStepSize` maps directly to FSS's `quantum` (the lookahead window). After each `fmi3DoStep`, the FMI3 adapter publishes `next_sync_time_sec = currentTime + stepSize`. This is the cleanest mapping; both concepts exist in both standards with equivalent semantics.

**Edge transaction**: FMI3's runtime variable types (`Float64`, `Int32`, `UInt8`…`UInt64`, `Boolean`, `Binary`) map directly to FSS's canonical `$transaction-data-type` values (`float64`, `int32`, `uint8`…`uint64`, `bool`, `bytes`). No extensions required for any of FMI3's physical signal types.

FMI3's `fmi3Binary` type additionally carries a `mimeType` attribute that identifies the codec or format of the binary payload, for example, CAN frames in the FMI Layered Standard for Bus (FMI-LS-BUS) use `fmi3Binary` with specific MIME types to carry CAN, LIN, or Ethernet bus operations. This maps cleanly onto FSS's `$transaction-data-type` extensibility mechanism: the MIME type string becomes a custom type tag (e.g., `"fmi3/dt/can-frame"`) registered via `/=`, the binary payload maps to `bytes`, and codec selection follows the same out-of-band agreement pattern already established in section 3.3. No schema changes are needed, the existing extension mechanism handles this case directly.

**Phase**: FMI3's phases (`Instantiated` → `Initialization Mode` → `Step Mode` → `Terminated`) maps onto FSS's `$phase-type` values: `elaboration`/`end_of_elaboration` cover FMI3's initialization, `start_of_simulation` and `simulation` cover Step Mode, and `end_of_simulation` covers termination. Not a perfect 1:1 correspondence, but sufficient for inter-node coordination. Where finer granularity is needed (e.g. distinguishing `Instantiated` from `Initialization Mode`), an adapter may introduce application-specific sub-phases within the appropriate 100-step index range (see 9.3).

**Control**: FSS's `start`/`pause`/`resume`/`stop` commands map naturally onto `fmi3EnterStepMode` and `fmi3Terminate`. The FMI3 adapter translates incoming `control` messages into the appropriate FMI3 API calls.

**Telemetry**: An FMI3 adapter could publish a single `fss/telemetry/default` message sourced from the FMI3 runtime (see 11.3): `run_state` reflects the FMU's state (`Initialization Mode`, `Step Mode`, `Terminated`); `sim_time_sec` is read from `fmi3GetTime` after each completed step; `active_edge_ids` lists the variable connections currently exchanging data.

**Quality of Service**: FMI3 defines no QoS concept; it is a step-function C API with no transport layer of its own. Priority, reliability, and congestion-control semantics are absent from the standard. An FSS adapter for FMI3 may set the `qos` field on outgoing FSS messages according to application policy, but the values have no counterpart in FMI3.
### C.3 Points of attention

**FMI3 Clock variables**: FMI3's Synchronous Clocks API (introduced in FMI 3.0 for event-driven scenarios such as ECU simulation) communicates the exact timing of discrete events across FMUs. This is a different model of computation compared to FSS's edge transaction, which is an abstract, transaction-level data exchange across a directed edge in the topology, not tied to any physical signal representation. An FMI3 adapter handling Clock variables would need to translate clock ticks into FSS `time` announcements plus transactions, but it requires careful implementation in the adapter.

**FMI3 String variables (`fmi3String`)**: FMI3 includes a `String` variable type, which might suggest a gap in FSS's canonical `$transaction-data-type` set. In practice, `fmi3String` is not used for physical signal exchange between models. It serves configuration (file paths, mode identifiers), logging, and legacy enumeration labelling, all of which are setup-time concerns. In an FSS adapter, these map to `topology-node.params` at elaboration time, not to runtime edge transactions. No `string` type is needed in `$transaction-data-type`.

### C.4 Conclusion

An FSS adapter for FMI3 is fully implementable without any schema changes. The canonical `$transaction-data-type` set covers all of FMI3's runtime physical signal types. The one area requiring careful adapter implementation is FMI3's Clock mechanism, which has no direct FSS equivalent and must be translated at the adapter boundary. This is a legitimate adapter responsibility; FSS deliberately leaves simulation-kernel-specific mechanisms to the adapter layer (see 2.3).

---

## Appendix D — Interoperability study: FSS and DCP (informative)

This appendix documents an initial assessment of how FSS relates to the Modelica Association Distributed Co-Simulation Protocol (DCP 1.0).

### D.1 Introduction

DCP is an application-level communication protocol designed to integrate real-time and non-real-time systems into distributed co-simulation environments. It consists of a data model, a finite state machine, a set of protocol data units (PDUs), and a description format for the participating simulation nodes. DCP uses a controller-node principle: a single DCP controller configures and controls one or more DCP simulation nodes over a network transport (UDP, TCP, or CAN), where each simulation node encapsulates a model or real-time system. The DCP controller owns the co-simulation scenario; it configures data routing between nodes, drives time stepping, and controls all phase transitions.

DCP was designed with FMI compatibility in mind and explicitly targets the integration of real-time systems alongside non-real-time simulation models, including hardware-in-the-loop scenarios.

### D.2 Architectural comparison with FSS

DCP and FSS both address distributed co-simulation infrastructure, but with fundamentally different architectural philosophies:

| Concern | DCP | FSS |
|---|---|---|
| Coordination model | Controller-node: one controller owns and configures all nodes | Distributed, peer-based: no participant owns any other |
| Topology | Configured at runtime by controller via `CFG_*` PDUs | Declared at deploy time in a standardized `topology` message |
| Time advancement | Controller-driven: controller sends `STC_do_step` to each participant | Distributed, peer-based: each participant announces `next_sync_time_sec` independently |
| Data routing | Controller configures initiator/target network addresses per node | Expressed structurally via `topology.edges[].imp` (see 4.2); resolving the name to actual transport parameters remains implementation-defined |
| Lifecycle control | Controller drives all state transitions via `STC_*` PDUs | `control` policy published on bus; configuration authority is implementation-defined |
| Real-time support | Explicitly targeted; real-time operating modes defined | Not addressed; message bus introduces non-deterministic latency |

### D.3 Policy mapping

Despite the architectural differences, individual DCP concepts map onto FSS policies as follows:

**Topology**: The DCP node description file (`.dcpx`) defines the simulation node's inputs, outputs, and data types, analogous to the FSS `topology` schema. In DCP, this information is used by the controller to configure connections at runtime; in FSS, it is expressed as a deploy-time `topology` message. The DCP node description is a static artefact; FSS's topology is a standardized graph of nodes and edges.

**Capability**: A DCP node advertises its supported transport protocols, data types, and real-time capabilities. These can be mapped onto FSS's `capability` policy with `participant_type` and `attributes`. Since each DCP node maps to exactly one FSS participant, `participant_type` identifies the DCP node's type from its node description file.

**Assignment**: FSS's `assignment` policy has no direct DCP equivalent. In DCP, the controller decides which simulation nodes exchange data with which others and configures this explicitly; in FSS, assignment is a standardized message expressing a resolved instance, published by the configuration authority without direct node involvement.

**Time advancement**: DCP's time stepping is strictly controller-driven: the controller sends `STC_do_step` to each node, which advances by the configured step size. FSS's `time` policy is distributed and peer-based: each participant independently announces its `next_sync_time_sec` and advancement occurs through collective agreement. These are different models of the same concern; both achieve synchronization, but DCP centralises the decision in the controller while FSS distributes it.

**Edge transaction**: DCP's data PDUs carry typed simulation values between nodes (and between controller and nodes). DCP's scalar types (`uint8`…`uint64`, `int8`…`int64`, `float32`, `float64`, `boolean`, `binary`) map directly onto FSS's canonical `$transaction-data-type` values with no extensions required. DCP's `binary` type maps onto FSS's `bytes` with an application-specific extension following the convention in section 3.3.

**Phase**: DCP's finite state machine (`Alive` → `Configuration` → `Configuring` → `Prepared` → `Initializing` → `Running` → `Stopping` → `Stopped`) maps onto FSS's `$phase-type` values: `elaboration` covers `Configuration`/`Configuring`, `end_of_elaboration` covers `Prepared`/`Initialized`, `start_of_simulation` covers the transition to `Running`, and `end_of_simulation` covers `Stopping`/`Stopped`. Where finer granularity is needed (e.g. distinguishing `Configuring` from `Prepared`), an adapter may introduce application-specific sub-phases using the index range between canonical FSS phases (see 9.3).

**Control**: DCP's controller issues `STC_*` PDUs to drive node state transitions. FSS's `control` policy carries the same intent — `"fss/command/start"`, `"fss/command/pause"`, `"fss/command/resume"`, `"fss/command/stop"` — but as a peer-to-peer message on the bus rather than a controller command directed at individual nodes.

**Telemetry**: DCP has no standardized telemetry or observability mechanism. FSS's `telemetry` policy would add standardized monitoring of participant state that DCP currently leaves to application-level instrumentation.

**Quality of Service**: DCP specifies no QoS configuration API in the standard itself. DCP is transport-agnostic: it supports UDP, TCP, CAN, and other transports as deployment choices. Rather than relying solely on transport-level guarantees, DCP defines its own application-level PDU sequence numbering mechanism that provides reliability tracking across all supported transports. This is a deployment-time and application-level concern, not a per-message configuration as in FSS. An FSS adapter bridging DCP traffic may use the FSS `reliability` field to signal whether a given policy message requires reliable delivery, providing a standardized QoS signal that DCP itself does not offer at the envelope level.
### D.4 Points of attention

**DCP is a co-simulation infrastructure standard, not an interoperability standard**: DCP and FSS are alternative approaches to a similar problem. A deployment using DCP as its co-simulation infrastructure would not simultaneously use FSS for the same purpose;  the two would need to be bridged at the infrastructure level, not at the simulation node-level introducing adapters.

**Controller-node vs. distributed peer-to-peer coordination**: DCP's controller assumes ownership of its nodes. It configures their data routing, drives their time steps, and controls their lifecycle. FSS explicitly avoids designating any participant as an owner of others. Bridging the two requires the FSS configuration authority to act as a DCP controller, becoming DCP-protocol-aware rather than simply publishing FSS messages on a bus. This is a fundamental conceptual difference, as FSS aims to keep the configuration authority implict.

**Runtime configuration vs. deploy-time topology**: DCP configures data routing at runtime through PDUs sent by the controller; FSS expresses topology and connections in the `topology` message only once, at deploy time. These reflect different philosophies about when connections are established and who decides to participate.

**Real-time integration**: DCP explicitly targets integration of real-time systems and Hardware in the Loop (HiL) test benches. FSS does not address real-time constraints, making it less suitable to support real-time scenarios as DCP targets.

### D.5 Conclusion

DCP and FSS address a similar problem — standardizing distributed co-simulation infrastructure — but with different architectural choices and constraints. DCP uses a controller-node approach with runtime configuration driven by a central controller; FSS proposes a distributed peer-to-peer-based approach with deploy-time topology and decentralised coordination. They are not naturally composable at the same level: rather than an adapter, bridging DCP and FSS would require a gateway that translates between the two coordination concepts. FSS could be positioned as an alternative to DCP's controller-node approach, offering a more decentralised coordination model at the cost of not addressing real-time integration scenarios.

---

## Appendix E — Interoperability study: FSS and SMP2 (informative)

This appendix documents an initial assessment if FSS be used as the interoperability layer between simulation nodes implementing the Simulation Modelling Platform Version 2 (SMP2) standard (ECSS-E-ST-40-07C) and other independently-built simulation nodes.

### E.1 Introduction

SMP2 is a component-based standard originating in the space simulation domain, developed to address the portability and reuse of simulation models across different simulation environments. It defines both the interfaces of simulation models and the interfaces of the simulation environment, so that models can be developed once and integrated into any SMP2-conformant platform without modification. The standard defines a C++ component model, a shared runtime environment with a scheduler and service interfaces, and a lifecycle state machine that governs how components are instantiated, connected, initialized, and executed.

Unlike FSS, which standardizes the message-level exchange between independently-running participants on a shared bus, SMP2 primarily addresses the integration of models within a single runtime environment, which is a complementary rather than competing concern. An FSS adapter for SMP2 therefore acts as a boundary between the SMP2 runtime and the FSS message bus, bridging what happens inside a simulation environment with the wider federated simulation.

### E.2 Mapping SMP2 concepts onto FSS

**Topology**: An SMP2 model instance appears as a `topology-node` with `type` matching the catalogue type name, `params` carrying the model's configuration fields, and connections between output and input fields becoming `topology-edge` entries. The SMP2 Catalogue (an XML document describing model types) maps naturally onto topology node type definitions. No schema extensions are required.

**Capability**: An SMP2 participant advertises its type via `participant_type`, drawn directly from the SMP2 Catalogue XML type name. The `attributes` field carries SMP2-specific metadata relevant to instance-resolution decisions, such as supported scheduling modes (`Real-Time`, `Free-Running`) and catalogue version. Since each participant hosts exactly one SMP2 model instance, `participant_type` directly identifies the model type. No FSS schema extensions are required.

**Assignment**: SMP2 has no equivalent assignment concept. Models are loaded into the SMP2 runtime environment through its own configuration mechanism, not through a standardized instance-resolution protocol. In an FSS federation, the `assignment` policy provides a standardized record of which FSS participant hosts which SMP2 model instance, observable on the message bus by any subscriber.

**Time advancement**: SMP2's `IScheduler` manages simulation time internally, scheduling events at simulation time, mission time, or epoch time. The FSS `time` policy's `next_sync_time_sec` maps onto the SMP2 scheduler's next scheduled event time. The FSS adapter hooks into the SMP2 execution loop to extract this and publish it to the message bus, gating the SMP2 scheduler's advancement until FSS's distributed synchronization barriers are satisfied.

**Edge transaction**: SMP2's dataflow communication connects output fields to input fields, either automatically (propagated immediately on update) or scheduled (on explicit request). The FSS adapter reads output fields at synchronization points and publishes them as FSS `transaction` messages, then writes received transactions back into input fields. SMP2's primitive types (`Bool`, `Int8`…`Int64`, `UInt8`…`UInt64`, `Float32`, `Float64`) map directly onto FSS's canonical `$transaction-data-type` values, which is a clean 1:1 mapping with no extensions required for scalar types.

**Phase**: SMP2's `IModel` defines a component lifecycle with states: `Created` → `Publishing` → `Configured` → `Connected` → `Initializing` → `Standby` → `Executing`. These map onto FSS's `$phase-type` values: `fss/phase/elaboration` covers the `Created`/`Publishing`/`Configured`/`Connected` states, `fss/phase/end_of_elaboration` covers `Initializing`, `fss/phase/start_of_simulation` covers the transition to `Executing`, and `fss/phase/end_of_simulation` covers shutdown.

**Control**: FSS's `start`/`pause`/`resume`/`stop` commands map onto SMP2 simulator state transitions via its `ISimulator` interface. The FSS adapter translates incoming `control` messages into the appropriate SMP2 service calls.

**Telemetry**: An SMP2 adapter derives a single `fss/telemetry/default` message from the SMP2 runtime services (see 11.3): `run_state` is mapped from the `ISimulator` state machine (`Standby` → `paused`, `Executing` → `running`); `sim_time_sec` is read from the SMP2 TimeKeeper service; `active_edge_ids` lists the field connections currently active between models.

**Quality of Service**: SMP2 does not define a transport layer. All communication between models occurs through direct C++ field connections within a shared runtime environment; priority, reliability, and congestion control are therefore not applicable concepts. An FSS adapter for SMP2 may set `qos` on outgoing FSS messages according to the nature of the data (e.g. `reliable` for phase announcements, `best-effort` for telemetry), but this has no SMP2 counterpart.
### E.3 Points of attention

**Communication model**: SMP2 defines a component model where all components share a common C++ runtime environment and communicate through direct field connections. It was not designed to address cross-boundary data exchange between independently-built execution environments. An FSS adapter sits within that same runtime, intercepting field values at synchronization points and publishing them as FSS `transaction` messages, and writing received transactions back into input fields. This is a deeper integration than adapters for standards that expose an external step-function or message-based API, but it does not imply any particular inter-process communication mechanism.

**External lifecycle control**: SMP2 defines a standardized simulation lifecycle state machine controlled via `ISimulator`. The FSS `control` policy maps directly onto this: `"fss/command/start"` and `"fss/command/resume"` trigger the transition from `Standby` to `Executing`; `"fss/command/pause"` returns to `Standby`; `"fss/command/stop"` terminates the simulation. The FSS adapter calls the appropriate `ISimulator` methods in response to incoming `control` messages. The SMP2 environment manages the actual state transitions through its own state machine. No custom scheduler takeover is required.

**Time synchronization gating**: While `ISimulator` provides external lifecycle control, the FSS adapter must also prevent the SMP2 scheduler from advancing past a distributed synchronization boundary until FSS's time coordination has completed. This requires the adapter to integrate with SMP2's execution loop at the point where the scheduler would normally advance; gating advancement until `next_sync_time_sec` from all relevant FSS participants has been received and the barrier satisfied. This is the primary implementation responsibility specific to distributed time management.

**Structure and array fields**: SMP2 exposes array fields and structure fields alongside scalar fields. Structured SMP2 fields (e.g., vectors, quaternions) would map onto FSS's `bytes` type with an application-specific `$transaction-data-type` value via the `/=` extension mechanism (see 3.3). The FNV-1a 32-bit hashing convention applies equally to SMP2 structure type names as to any other socket value.

### E.4 Conclusion

An FSS adapter for SMP2 is fully implementable without any schema changes. The canonical `$transaction-data-type` set covers all of SMP2's primitive types; structure and array fields map onto the existing `bytes` type with application-specific extensions. SMP2's `ISimulator` interface provides standardized lifecycle control that maps directly onto FSS's `control` policy, no custom scheduler takeover is needed. The phase and control mappings are sufficient for inter-node coordination. The primary implementation responsibility specific to this adapter is time synchronization gating: preventing the SMP2 scheduler from advancing past a distributed synchronization boundary until FSS's time coordination has completed. This is consistent with the objective of FSS to address simulation-kernel-specific integration in the adapter layer, by design (see 2.3).

---

## Appendix F — Interoperability study: FSS and ED247/VISTAS (informative)

This appendix documents an initial assessment if FSS be used as the interoperability layer between simulation nodes implementing the ED247/VISTAS standard (EUROCAE ED-247) and other independently-built simulation nodes.

### F.1 Introduction

ED247, also known as VISTAS (Virtual Interoperable Simulation for Tests of Avionics Systems), defines a lightweight and efficient way to virtualize avionic signals and digital buses on a standard Ethernet communication bus, in the context of full simulation or hybrid test benches. The core mechanism encapsulates I/O or bus information in UDP multicast datagrams on an Ethernet network, allowing virtualized computers to interconnect and run distributed simulations as if they were the real avionics devices. ED247 is therefore already a network-native, message-based standard, making it architecturally well-aligned with FSS's message bus concept.

### F.2 Mapping ED247 concepts onto FSS

**Topology**: An ED247 virtual component appears as a `topology-node` with a type reflecting its role (e.g., `"ed247/a429-source"`, `"ed247/a664-endpoint"`). ED247 treats virtual components as black boxes, with emphasis on the exchanges that respect the Interface Control Documents (ICDs) defined for the real components. The ICD's signal definitions map naturally onto `topology-edge` entries. No schema extensions are required.

**Capability**: An ED247 participant advertises its channel type via `participant_type` and `attributes`. Supported avionics-specific protocols include A664, A429, A825, SERIAL, ETH, ANALOG, DISCRETE, NAD and VNAD. These map directly onto FSS `capability` attributes. The FSS `priority` field provides a static tiebreaker when multiple ED247 participants can host the same channel type.

**Assignment**: ED247 does not define a runtime assignment mechanism. Component instance assignment is determined statically by the ICD before any simulation runs. In an FSS federation, the `assignment` policy formalizes this static instance assignment as a standardized, bus-observable record, making what was previously only known from the ICD document visible to all federation participants at runtime.

**Time advancement**: ED247 Rev B introduced state machine and time management as new features. In Rev A, time management is minimal, as UDP multicast provides no inherent synchronization. The FSS `time` policy's `next_sync_time_sec` would need to be driven by the application's own timing model or an external timekeeper in Rev A deployments. Rev B's time management additions make this mapping significantly more direct.

**Edge transaction**: ED247 carries complete avionic bus frames as its atomic unit, i.e., ARINC 429 words, A664 frames, discrete signals, analog values, encapsulated in UDP datagrams. These map onto FSS's `bytes` type with application-specific `$transaction-data-type` values (e.g., `"ed247/dt/a429"`, `"ed247/dt/a664"`, `"ed247/dt/discrete"`, `"ed247/dt/analog"`) registered via the `/=` extension mechanism. The FNV-1a 32-bit hashing convention defined in section 3.3 applies to these type name strings in binary encodings.

**Phase**: FSS's `$phase-type` values cover the ED247 component phasing adequately: `elaboration` covers initialisation and configuration, `start_of_simulation` covers the transition to active data exchange, and `end_of_simulation` covers shutdown.

**Control**: ED247 Rev B introduced component command and control as a new feature. FSS's `control` policy maps onto this mechanism for Rev B-compliant implementations. For Rev A, which has no standardized command and control mechanism, lifecycle control must be handled at the application level.

**Telemetry**: An ED247 adapter derives a single `fss/telemetry/default` message from the virtual component runtime (see 11.3): `run_state` reflects the ED247 component state; `sim_time_sec` is available from the ED247 time management service in Rev B deployments (in Rev A, it must be tracked at the application level); `active_edge_ids` lists the currently active ED247 channels.

**Quality of Service**: ED247 operates over UDP multicast on Ethernet and relies on deterministic avionics network scheduling rather than QoS configuration. The standard defines no priority, reliability, or congestion-control API; delivery is best-effort by design, with the real-time network providing determinism through scheduling rather than protocol mechanisms. An FSS adapter for ED247 should set `qos` based on the requirements of the message itself: for example, `priority: "fss/qos/priority/realtime"` for time-critical avionics signals, and `reliability: "fss/qos/reliability/best-effort"` for high-frequency data where occasional loss is acceptable.
### F.3 Points of attention

**Bus-frame orientation**: ED247 carries complete avionic bus frames as its atomic unit, not scalar values. An FSS adapter carries these as `bytes` payloads with a corresponding `$transaction-data-type` tag; correct and complete, but the receiving participant requires the appropriate codec to decode the bus frame format. The extension mechanism handles this cleanly; the codec agreement follows the same out-of-band pattern described in section 3.3.

**Time synchronization in Rev A.**: ED247 Rev A has no built-in synchronization. Components exchange data asynchronously over UDP. Mapping FSS's `time` policy onto Rev A requires the adapter to impose synchronization barriers that ED247 itself does not enforce, which must be handled at the application level. Rev B deployments benefit directly from the standardized time management added in that revision.

**Topology from ICD**: ED247 does not define a runtime topology discovery mechanism. Component connectivity is specified statically in the ICD. The FSS `topology` and `capability` schemas would be populated from the ICD at deployment time, not dynamically at runtime. This is a configuration step, not a fundamental limitation.

**Real-time and hardware-in-the-loop**: ED247 is specifically designed for hybrid test benches where real avionics hardware coexists with virtual models; a hardware-in-the-loop context where signal exchange must meet strict determinism and latency requirements. FSS does not address real-time constraints: its message bus introduces software-level latency and jitter that may be incompatible with the timing requirements of a live hardware bench. Furthermore, in a HiL configuration, the real hardware typically drives the simulation clock externally. The FSS `time` policy assumes software participants coordinate time among themselves, while in a HiL bench time is externally imposed and the FSS adapter must follow it rather than negotiate it. These are genuine limitations of applying FSS in hard real-time HiL scenarios; FSS is better suited to the fully-virtual side of a hybrid bench, with the ED247 adapter providing the boundary between the real-time hardware domain and the FSS simulation view.

### F.4 Conclusion

An FSS adapter for ED247/VISTAS is fully implementable without any schema changes. Because ED247 is already a message-based standard operating over Ethernet/UDP, the adapter's primary role is protocol translation rather than bridging fundamentally different communication paradigms. As such, FSS could wrap ED247 UDP datagrams into FSS `transaction` messages and vice versa. The bus-frame data model maps cleanly onto FSS's `bytes` type with application-specific `$transaction-data-type` extensions. ED247 Rev B is a significantly better fit than Rev A due to its time management and command/control additions. A key limitation is that FSS does not define real-time constraints, making it best positioned on the fully-virtual side of a hybrid bench, with the ED247 adapter acting as the boundary to the real-time hardware domain.

---

## Appendix G — Interoperability study: FSS and HLA (informative)

This appendix documents an initial assessmentif FSS be used as the interoperability layer between simulation nodes implementing the High Level Architecture (HLA, IEEE 1516-2025) and other independently-built simulation nodes.

### G.1 Introduction

HLA is a general-purpose architecture for distributed modeling and simulation, defined by a family of three IEEE standards (Framework and Rules, Federate Interface Specification, Object Model Template). At the core of HLA sits the Run-Time Infrastructure (RTI), which manages the flow of data between federates. When a federate wants to join a federation, it must agree to comply with a shared data model that specifies the shared objects and interactions used to exchange data. HLA is therefore not itself a simulation protocol but a framework within which simulation protocols are defined, a key architectural distinction when considering interoperability with FSS.

Unlike FSS, HLA standardizes the session-establishment layer: federates connect to the RTI, create or join a federation execution through standardized service calls. A standardized join mechanism that FSS deliberately leaves implementation-defined (see 2.4). This means the two standards occupy partially overlapping but distinct architectural spaces.

### G.2 Mapping HLA concepts onto FSS

**Topology**: HLA's Federation Object Model (FOM) defines object classes and their attributes, a shared data model for the whole federation. This maps onto FSS `topology`: each HLA object class becomes a `topology-node` type, and each attribute that flows between federates becomes a `topology-edge`. The FOM is a static schema document populated at deployment time. No FSS schema extensions are required.

**Capability**: An HLA federate's Simulation Object Model (SOM) describes which shared object types it can publish and which it subscribes to. This maps onto FSS `capability`: `participant_type` identifies the shared object type the federate hosts, and `attributes` carries SOM metadata relevant to instance resolution, for example, whether the federate manages ownership of particular object attributes. No FSS schema extensions are required.

**Assignment**: Standard assignment resolution applies. HLA's RTI manages ownership of object attributes internally, but from an FSS perspective the assignment schema captures which participant hosts which topology node; the ownership mechanics within HLA remain internal to the federate and RTI.

**Time advancement**: HLA has a rich and well-developed time management model. Federates request time advancement via `TimeAdvanceRequest` and receive a `TimeAdvanceGrant` from the RTI once all other federates have advanced sufficiently. This maps cleanly onto FSS's `time` policy: the FSS adapter publishes `next_sync_time_sec` corresponding to the federate's requested advancement time, and gates actual advancement until the FSS synchronization barrier is satisfied. HLA's Lookahead value maps directly onto FSS's `quantum`.

**Edge transaction**: HLA exchanges data via attribute updates (`UpdateAttributeValues`) and interactions (`SendInteraction`). Attribute updates carry typed values defined in the FOM; interactions carry parameters. Both map onto FSS `transaction` messages. HLA's basic data types (`HLAinteger32`, `HLAfloat64`, `HLAboolean`, `HLAopaqueData`) map onto FSS's canonical `$transaction-data-type` values (`int32`, `float64`, `bool`, `bytes`). Complex HLA data types (arrays, fixed records, variant records) map onto FSS's `bytes` with application-specific `$transaction-data-type` values via the `/=` extension mechanism, following the convention in section 3.3.

**Phase**: HLA defines a federation lifecycle through its federation management services: federation creation, federate joining, synchronization points, and federation destruction. FSS's `$phase-type` values map onto this: `elaboration` covers federation creation and joining, `end_of_elaboration` covers the synchronization point that signals all federates are ready, `start_of_simulation` covers the transition to time-advancing execution, and `end_of_simulation` covers federation destruction. HLA's synchronization points are particularly relevant here; they are the mechanism by which all federates agree a phase transition has occurred, directly analogous to FSS's phase quorum (see chapter 9).

**Control**: FSS's `control` policy maps onto HLA's federation management services: `"fss/command/start"` triggers the time management activation and simulation start, `"fss/command/pause"` could be implemented via a coordinated synchronization point that holds all federates, `"fss/command/resume"` releases that hold, and `"fss/command/stop"` triggers resignation and federation destruction. HLA does not have a standardized pause/resume mechanism. This would require a FOM-level convention for coordinating halts.

**Telemetry**: HLA has no standardized monitoring mechanism of its own; FSS's `telemetry` policy adds this capability to HLA-based federates. An HLA adapter could derive a single `fss/telemetry/default` message from the RTI (see 11.3): `run_state` reflects the federate's current HLA lifecycle state; `sim_time_sec` is read from the most recent `TimeAdvanceGrant` received from the RTI; `active_edge_ids` lists the attribute subscriptions currently active.

**Quality of Service**: HLA's RTI manages reliability and ordering internally, but the HLA standard does not specify a network protocol or expose a per-message QoS configuration. Reliability and ordering behaviour are RTI-implementation-defined and therefore incompatible with FSS's explicit `qos` field. An FSS gateway federate may apply `reliability: "fss/qos/reliability/reliable"` to interaction-derived messages and `priority` based on the interaction's declared importance in the FOM, but there is no standardized HLA mechanism from which to derive these values automatically.
### G.3 Points of attention

**Architectural scope overlap**: HLA and FSS address partially overlapping concerns. HLA standardizes the entire federation infrastructure (session management, data exchange, time management, ownership) through the RTI. FSS standardizes only the schema and message envelope, leaving infrastructure entirely implementation-defined. A deployment that uses both would need to decide whether the RTI or the FSS message bus is the primary data transport; the two are not naturally composable as peers. The most natural relationship is for FSS to act as a gateway standard that bridges HLA federations with non-HLA simulation nodes, rather than replacing or wrapping the RTI for federate-to-federate communication.

**RTI as the transport**: HLA federates communicate exclusively through the RTI, direct federate-to-federate communication is explicitly prohibited by the HLA federation rules. An FSS adapter for HLA would therefore be implemented as a federate itself, bridging between the RTI and an FSS message bus. This is a well-understood pattern (gateway federate) and does not require schema changes on either side.

**Ownership management**: HLA's attribute ownership management (transferring ownership of object attributes between federates) has no direct FSS equivalent. For the purposes of an FSS adapter, ownership would be resolved at elaboration time through FSS's assignment policy, with the adapter holding ownership for all attributes of its hosted objects for the duration of the simulation.

**Complex data types**: HLA supports rich structured data types through its Object Model Template (OMT), supporting fixed records, variant records, and arrays. These map onto FSS `bytes` with application-specific `$transaction-data-type` extensions, but requires shared codec definitions as described in section 3.3.

### G.4 WebLVC — a HLA companion standard

A notable companion to HLA is WebLVC (Web Live Virtual Constructive), a SISO standard that extends HLA federation participation to web-based clients over WebSocket using a JSON message envelope. WebLVC wraps each interaction or object update in a typed JSON message — a `messagetype` field identifies the content, and the payload carries the domain data — which is structurally very similar to FSS's own `message` envelope with its `policy` field (see chapter 3). This parallel is not coincidental: both standards address the same fundamental problem of making the message type self-describing in the content rather than relying on channel addressing alone.

An FSS adapter bridging to an HLA/WebLVC federation would therefore find the envelope mapping particularly natural, with the FSS `$policy-type` socket corresponding directly to WebLVC's `messagetype` discriminator. The FNV-1a 32-bit hashing convention defined in section 3.3 would apply to WebLVC message type strings in the same way it applies to any FSS socket value, enabling efficient binary discrimination without additional schema changes.

### G.5 Conclusion

An FSS adapter for HLA is implementable, but the relationship between the two standards is more nuanced than for other standards assessed in these appendices. HLA and FSS address overlapping architectural concerns at different levels of specificity. HLA standardizes the full federation infrastructure including the RTI, while FSS standardizes only the schema and envelope. The most natural integration pattern is a gateway federate: an HLA-compliant federate that also publishes and subscribes on an FSS message bus, bridging between the two worlds. This requires no FSS schema changes. The primary points of attention are the architectural scope overlap, the prohibition on direct federate communication (requiring a gateway approach), and ownership management.

---

## Appendix H — Interoperability study: FSS and SystemC (informative)

This appendix documents an initial assessment: can FSS be used as the interoperability layer between simulation nodes implementing the SystemC standard (IEEE 1666-2023) and other independently-built simulation nodes.

### H.1 Introduction

SystemC is an IEEE standard (IEEE 1666-2023) and class library build on top of C++ enabling system-level modeling of semiconductor System-on-Chip (SoC) hardware. A SystemC model is structured as a hierarchy of modules, each exposing ports connected through channels, or TLM-2.0 sockets. Module behaviour is expressed through processes that react to events and signals. Simulation time is managed by a discrete-event kernel.

SystemC defines two simulation paradigms relevant to FSS integration: signal-level and transaction-level modelling (TLM-2.0), where TLM communication is abstracted as function calls on sockets. Both paradigms are (currently) single-thread: all modules, channels, and processes share a single address space and a single simulation kernel. Exposing a SystemC simulation as a participant in an FSS federation therefore requires an adapter that bridges executions in a single-thread SystemC kernel with the distributed nature of the FSS message bus.

### H.2 Mapping SystemC concepts onto FSS

**Topology**: A SystemC module hierarchy maps directly onto FSS `topology`: each module (`sc_module`) instance becomes a `topology-node` with `type` corresponding to its class name, `id` as the instance name, and `params` carrying any constructor arguments or CCI parameters. Connections between ports become `topology-edge` entries, with `initiatorHandle` and `targetHandle` naming the port or socket. No FSS schema extensions are required.

**Capability**: A SystemC participant advertises its `participant_type` (the `sc_module` class name it instantiates) and any relevant `attributes`. The `interfaces` field declares the named ports the module exposes, with `fss/porttype/initiator` for a TLM-2.0 initiator socket and `fss/porttype/target` for a TLM-2.0 target socket, and `data_type` identifying the signal or transaction type. FSS does not define  interfaces to support regular signal-level inout ports or FIFOs, this is considered an application-specific extension.

**Assignment**: SystemC has no native concept of distributed assignment of simulation nodes; all modules are instantiated within a single simulation context. In an FSS federation, the `assignment` policy records which FSS participant hosts which topology node, making the hosting relationship explicit and observable on the message bus.

**Time advancement**: SystemC's simulation time is driven entirely by the internal kernel; `sc_start()` starts the simulation, and methods such as `wait` and `next_trigger` advance the simulation time. In an FSS federation, the adapter publishes `next_sync_time_sec` corresponding to the next event scheduled by the kernel, which can be either derived from the quantum keeper or the next scheduled process activation by the SystemC discrete-event kernel. A SystemC adapter should manage the time synchronization between the internal SystemC kernel and the distributed time coordination done by FSS.

**Edge transaction**: SystemC signal-level communication carries typed values, which are directly mappable onto FSS's canonical `$transaction-data-type` scalar values (e.g., `fss/dt/bool`, `fss/dt/uint8`, `fss/dt/float64`, etc.). TLM-2.0 communication uses the generic payload, which maps onto an application-specific `$transaction-data-type` extension (e.g., `"tlm/dt/generic-payload"`) as described in chapter 8. In both cases the adapter reads the value at synchronization points and publishes it as an FSS `transaction` message.

**Phase**: SystemC defines a well-structured phases that maps directly onto FSS's `$phase-type` values, where module construction, elaboration, and simulation map to the FSS counterparts `fss/phase/construction` and `fss/phase/elaboration`, `fss/phase/start_of_simulation`, etc.

**Control**: SystemC provides `sc_start`, `sc_pause`, and `sc_stop` for lifecycle control, which map directly onto FSS `"fss/command/start"`, `"fss/command/pause"` and `"fss/command/stop"`, respectively.

**Telemetry**: SystemC has two mechnisms to share simulation kernel status or module state: signal tracing using `sc_trace` or information, warning and error reporting using the `sc_report` mechanism. A SystemC adapter could publish a single `fss/telemetry/default` message derived from the kernel's status: `run_state` reflects the current `sc_status` value; `sim_time_sec` can be read from `sc_time_stamp`. FSS `active_edge_ids` can list the currently active port bindings.

**Quality of Service**: SystemC does not define a transport layer. Signal and TLM-2.0 communication occurs through direct C++ method calls within a shared address space; priority, reliability, and congestion control are therefore not applicable concepts. An FSS adapter for SystemC may apply `qos` to outgoing FSS messages based on the nature of the data: for example, `reliability: "fss/qos/reliability/reliable"` for phase announcements, and `priority: "fss/qos/priority/data"` for routine signal transactions.
### H.3 Points of attention

**One-time construction and elaboration**: SystemC's module hierarchy is fixed at elaboration time and cannot change while the kernel is running. Any topology change requires a restart of the simulation process. This is a structural constraint of the SystemC kernel, not of the FSS topology schema, which could support incremental deploys. Therefore, an FSS deployment with SystemC participants should accommodate a workflow supporting a complete restart or reconfiguration of the module elaboration before simulation.

**Delta-cycle semantics**: SystemC's discrete-event kernel resolves signal updates through delta cycles — multiple rounds of event-updates at the same simulated time before time actually advances. Within a single SystemC process these are handled transparently, but when a signal update must propagate to a different FSS participant, the adapter must decide when to publish: either after every delta cycle (potentially generating many small transactions at the same timestamp), or only at time-step boundaries (losing within-step delta semantics). This is the distributed delta-cycle problem noted in chapter 12 (Event and transaction-triggered synchronization).

**In-process communication model**: SystemC is designed for communication within a single runtime environment. The FSS adapter acts as a boundary between the SystemC kernel's internal signal and channel communication and the FSS message bus, intercepting values at synchronization points. This is a deeper integration than adapters for standards that already expose an external step-function or message-based API.

**TLM-2.0 timing annotation**: TLM-2.0's loosely-timed style uses a `sc_time& delay` parameter passed to `b_transport()` as a timing annotation, not a field of the generic payload. The FSS adapter should therefore map this delay onto the edge's `quantum` value from the topology rather than including it in the transaction payload (see chapter 8).

**LT vs AT abstraction choice**: An adapter binding TLM-2.0 communication onto FSS edge transactions has to choose between the loosely-timed (LT) and approximately-timed (AT) interfaces, a choice with consequences for pipelining and fan-out that a future revision should address. An LT-style binding, built on the blocking `b_transport()` call, is the simpler of the two but serializes per call site: a process cannot issue a second transaction before the first returns, so edges requiring multiple outstanding in-flight transactions would need the AT interface instead. An AT-style binding, built on the non-blocking `nb_transport()` calls and their four-phase handshake, supports pipelining but requires the adapter to represent that handshake across the FSS edge, adding complexity not addressed here. Independent of which interface is chosen, participants with many edges between them require index-based multiplexing (e.g., `tlm_utils::multi_passthrough_initiator_socket`/`target_socket`) rather than one adapter instance per edge.

**No direct-memory interface (DMI)**: TLM-2.0's DMI optimization, which grants an initiator a direct pointer into a target's memory to bypass per-transaction calls, is inherently local to a single SystemC process sharing one address space, and is therefore out of scope for a node-to-node (edge), schema-based FSS exchange.

### H.4 Conclusion

An FSS adapter for SystemC is fully implementable without any schema changes. The FSS phase sequence was designed with SystemC's phases in mind, and the control commands match with the functions to start, stop or pause the SystemC kernel. Both signal-level and TLM-2.0 communication map cleanly onto FSS `$transaction-data-type` values. The primary responsibility of an FSS SystemC adapter is managing the coupling between SystemC's internal discrete-event kernel and FSS's distributed time synchronization, in terms of time and quantum synchronization, as well as deciding how to handle the delta-cycle semantics across participant boundaries.

---

## Appendix I — References (informative)

This document draws on, or its proof-of-concept implementation chooses, the following external standards and technologies. None of them are part of what this document standardizes; they're listed here for traceability.

- [1] Accellera Systems Initiative, <https://accellera.org/>
- [2] Concise Binary Object Representation (CBOR), RFC 8949, <https://cbor.io/>
- [3] Concise Data Definition Language (CDDL), RFC 8610, <https://www.rfc-editor.org/rfc/rfc8610>
- [4] Distributed Co-Simulation Protocol (DCP), Version 1.0, Modelica Association, <https://dcp-standard.org/>
- [5] ED247/VISTAS, EUROCAE ED-247, <https://www.eurocae.net/product/ed-247-technical-specification-for-virtual-interoperable-simulation-for-tests-of-avionics-systems-in-virtual-or-hybrid-bench/>
- [6] Functional Mock-up Interface (FMI), Version 3.0, <https://fmi-standard.org/>
- [7] High Level Architecture (HLA), IEEE 1516-2025, <https://standards.ieee.org/ieee/1516/6687/>
- [8] Simulation Modelling Platform (SMP2), ECSS-E-ST-40-07C Rev.1, <https://ecss.nl/standard/ecss-e-st-40-07c-rev-1-simulation-modelling-platform-level-1-5-august-2025/>
- [9] Svelte Flow, <https://svelteflow.dev/>
- [10] SystemC, IEEE 1666-2023, <https://ieeexplore.ieee.org/document/10246125>
- [11] WebLVC, SISO-STD-017-2022, <https://www.sisostandards.org/>
- [12] Zenoh, <https://zenoh.io/>
- [13] FNV, https://datatracker.ietf.org/doc/html/draft-eastlake-fnv-17.html


---
