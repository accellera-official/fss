# topology/ — FSS topology language

**Tier-2 WG artefact; under development.**

The topology language is the weakest-defined part of the FSS standard today.
It is the statement of *which endpoints join which channels over which transport*,
plus node construction and placement.  It answers: "who is in this federation, how
are they wired, and where does each participant run?"  Everything else — carrier
types, time synchronisation, configuration — is already defined at Tier 1 and
Tier 2; topology is the remaining piece that a generic orchestrator needs in order
to bring up a federation without bespoke glue.

This directory will hold the normative topology schema once the WG ratifies it.
Today it is empty; the current state is documented below.

---

## What exists today

### 1. Reference C structs in the runtime orchestrator

`reference/runtime/orchestrator/include/fss/runtime/engine.h` contains the
**non-normative** C representation the reference orchestrator uses internally:

| Struct | Role |
|---|---|
| `fss_node_spec` | one node: `name`, `model` path |
| `fss_edge_spec` | one directed edge: `from_node`/`from_ep`, `to_node`/`to_ep`, `roundtrip` flag, `flags`, `kind` |
| `fss_plan_t` | complete plan: `nodes[FSS_PLAN_MAX_NODES=8]`, `edges[FSS_PLAN_MAX_EDGES=32]`, transport and orchestration parameters |

Edge `kind` encodes transport: `FSS_XK_INPROC=0`, `FSS_XK_SHM=1`, `FSS_XK_ZENOH=2`.

These caps and field names are **not normative**.  They are the reference
orchestrator's internal data structures, not the standard topology schema.

### 2. The `control::plan` carrier (standard)

`protocols/control/plan.jsonnet` defines the carrier the orchestrator sends to
each agent at startup.  The **carrier itself is standard** (Tier 2); the step
vocabulary it carries is not:

| Slot | Bytes | Meaning |
|---|---|---|
| `PlanJson` | 0–3071 (3072 B) | UTF-8 JSON: array of step objects `{op, a0, a1, a2, xport, rt, fl}`, sink-first order |
| `Status` | 3072 | reply code |
| `core::Extensions` | — | sub-meta for future extensibility |

The JSON step vocabulary (`op`, `a0`, `a1`, `a2`, etc.) is the reference
orchestrator's non-normative affair; a standard topology schema will replace it.

### 3. `control::OpCode` enum

`atoms/control/OpCode.libsonnet` defines the operation codes the reference
orchestrator places in the `op` field of each plan step:

| Code | Value | Meaning |
|---|---|---|
| `Ping` | 0 | connectivity check |
| `Construct` | 1 | load and construct a node |
| `Server` | 2 | bind a channel as server |
| `Client` | 3 | bind a channel as client |
| `Arm` | 4 | arm for simulation |
| `Bind` | 5 | bind a data edge |
| `Stop` | 6 | tear down |
| `Done` | 9 | plan end marker |

These codes are defined as WG vocabulary (Tier 2).  Their precise semantics in
a normative topology schema are pending.

### 4. Plan parsing in the reference agent

`reference/runtime/agent-core/agent_core.c` contains the reference implementation
of plan parsing and dispatch.  It interprets the `control::plan` JSON payload and
drives the `OpCode` sequence.  This code is **non-normative reference
implementation** (Tier 3).

---

## WG candidate topology schema

The two FSS architecture papers define candidate CDDL schemas for the
topology.  The 32v1 paper (§4 Topology Policy) is the current working target;
the 24v7 paper (§3 Topology Policy) is an earlier version retained for reference.

### Working target schema (32v1)

```cddl
topology = {
  id: tstr,
  nodes: [* topology-node],
  edges: [* topology-edge],
}

topology-node = {
  id: tstr,
  type: tstr,
  placement: tstr / null,
  params: { * tstr => any },
  graph_id: tstr / null,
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

Key design points:

- `nodes[].placement`: explicit participant placement override (`participant_id`)
  or `null` for auto-resolve.  This is the hook for distributed deployments.
- `nodes[].graph_id`: composite node marker; a non-null `graph_id` means this
  node is itself a sub-topology (nested federation).  `null` for leaf nodes.
- `edges[].quantum`: minimum simulated-time lookahead bound for the edge.
  Cross-participant edges require a positive quantum for time-decoupled execution.
- `edges[]` are directed; `source`/`sourceHandle` and `target`/`targetHandle`
  name the endpoint on each side.

### Earlier version (24v7)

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

Differences from the 32v1 target: uses `partition` (not `placement`), adds
`run_id` and `version` to the top-level record, and has no `graph_id` on nodes
(no composite-node support in this version).

---

## Why this blocks external orchestrators

Today, any orchestrator other than the reference one must reverse-engineer the
`PlanJson` step vocabulary from `agent_core.c` and `control::OpCode` to bring up
a federation.  There is no schema document it can validate against, and the step
field names (`a0`, `a1`, `a2`) are positional and undocumented outside the source.

Until the WG ratifies a normative topology schema (and the reference orchestrator
migrates to it), external orchestrators cannot be written from the standard alone.
This is the principal remaining gap between "reference-only" and "genuinely
multi-implementation" FSS federations.

The candidate schema above is the WG's working target.  The migration path is:

1. Ratify the CDDL schema (possibly this directory's `topology.cddl`).
2. Rename `PlanJson` or add a new slot that carries the structured form.
3. Update `agent_core.c` to parse the structured form.
4. Deprecate the positional step vocabulary.
