# sim:: — Simulation lifecycle and time-advance atoms

Primitives for simulation phase-transition and time-advance exchange.
Used by the sim-events protocol; reusable for any simulator lifecycle
handshake.

## Catalogue

| Atom             | Version | wire           | byte_size | mutable_by | read_by   | phase    | Description                                                                                                                                         |
|------------------|---------|----------|-----------|------------|-----------|----------|-----------------------------------------------------------------------------------------------------------------------------------------------------|
| [`sim::EventCode`](EventCode.libsonnet) | 1       | `uint .size 4` | 4         | initiator  | target    | request  | Phase or time-advance event.  Allowed values: `Bound = 0`, `Elaborated = 1`, `Started = 2`, `Paused = 3`, `Resumed = 4`, `Stopped = 5`, `AdvanceTime = 6`, `EventBoundary = 7`. |
| [`sim::Time`](Time.libsonnet)           | 1       | `uint .size 8` | 8         | initiator  | target    | request  | Absolute simulation time in femtoseconds.  Relevant for `AdvanceTime` and `EventBoundary` events.                                                   |
| [`sim::Status`](Status.libsonnet)       | 1       | `uint .size 4` | 4         | target     | initiator | response | Response code, written by target.  Allowed values: `Ok = 0`, `Failed = 1`.                                                                          |

## Status

Minimal viable for individual phase-transition request/response
carriers.  Multi-message phase choreography — cross-carrier ordering,
time-grant negotiation, and barrier synchronisation — is
design-pending.  Tracked in
[docs/design/open-issues.md](../../../docs/design/open-issues.md)
under the simulation-lifecycle issue.

## Future atoms

- `sim::TimeGrant` — time quantum offered by a time-management authority.
- `sim::BarrierId` — identifies a synchronisation barrier for multi-participant time advance.
- `sim::PhaseFlags` — modifier bits (e.g., non-blocking, advisory).
