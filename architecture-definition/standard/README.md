# Standard

TypeScript interfaces and types mirroring the FSS architecture doc's CDDL schemas
(`docs/fss_architecture_definition.md`). The directory layout mirrors the wire
`$policy-type` strings themselves — `standard/fss/policy/<name>/v1/<name>.ts` for
`"fss/policy/<name>/v1"` — so the path to a schema and the wire value that identifies it
on the bus are the same string, just with `/` in place of the policy prefix's slashes.

| File | Chapter | Exports |
|---|---|---|
| `fss/policy/message/v1/message.ts` | 3 (message envelope) | `PolicyType`, `Qos`, `PriorityType`, `ReliabilityType`, `CongestionControlType` |
| `fss/policy/topology/v1/topology.ts` | 4 (topology) | `Topology`, `TopologyNode`, `TopologyEdge`, `TopologyEnvelope` |
| `fss/policy/capability/v1/capability.ts` | 5 (capability) | `Capability`, `Port`, `PortType`, `CapabilityEnvelope` |
| `fss/policy/assignment/v1/assignment.ts` | 6 (assignment) | `Assignment`, `Resolution`, `AssignmentEnvelope` |
| `fss/policy/phase/v1/phase.ts` | 9 (phase) | `PhaseMessage`, `PhaseType`, `PHASE_INDEX`, `PhaseEnvelope` |
| `fss/policy/telemetry/v1/telemetry.ts` | 11 (telemetry) | `TelemetryDefault`, `RunState`, `TelemetryEnvelope` |

There is no barrel `index.ts` — every consumer imports the concrete file it needs
directly (e.g. `standard/fss/policy/topology/v1/topology.ts`), matching how the policy
strings themselves are never abbreviated on the wire either.

This directory is the single source of truth for *wire shape*: both `backend/` and
`frontend/` import these types rather than each maintaining their own duplicate,
independently-drifting copies. It carries no transport logic of its own (no Zenoh, no
publish/subscribe) — that stays in each side's own policy modules
(`frontend/src/topology.ts`, `backend/participant.ts`, etc.), which import their payload
and envelope shapes from here.

Everything here is a type-only export (`interface`/`type`) except `PHASE_INDEX` (chapter
9.3's canonical anchor table, an actual runtime constant, currently only imported by the
backend). Importing modules should use `import type { ... }` wherever possible — under
`verbatimModuleSyntax`, this guarantees the import is fully erased at compile time, which
also means bundlers (e.g. Vite) never need filesystem permission to actually load a file
from outside their project root at dev-server runtime.

`/v1` inside each policy's own directory mirrors the wire protocol's own `$policy-type`
versioning scheme (chapter 3.2): a hypothetical future `fss/policy/topology/v2/` would
exist alongside `v1`, not replace it.

`package.json` at this directory's root sets `"type": "module"` — without it, Node
resolves these `.ts` files as CommonJS by default, which `tsc` rejects for a top-level
`export const` (`PHASE_INDEX`) under `verbatimModuleSyntax`.
