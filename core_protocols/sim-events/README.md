# sim-events/ — simulation lifecycle and time-advance protocol

Coordinates phase transitions and time advancement between an FSS
host and the artefacts it has loaded.  v0.1 specifies only individual
single-carrier request/response events; cross-carrier choreography
is design-pending.

## Canonical definition

The canonical protocol definition is [`event.jsonnet`](event.jsonnet).
There is no C binding yet.

## Atom composition

| Offset | Size | Atom              |
|--------|------|-------------------|
| 0      | 4    | `sim::EventCode`  |
| 4      | 4    | (padding)         |
| 8      | 8    | `sim::Time`       |
| 16     | 4    | `sim::Status`     |
| 20     | 4    | (padding)         |
| —      | —    | `core::Extensions` (sub-meta; no data bytes) |

Atom definitions: [`atoms/sim/`](../../atoms/sim/) and
[`atoms/core/`](../../atoms/core/).

Per-field mutability, role, and phase are intrinsic to each atom; see
the atom catalogue.

## Sequence (single phase-transition)

```mermaid
sequenceDiagram
    participant Host as Initiator (host)
    participant Artefact as Target (artefact)

    Note over Host: build carrier:<br/>EventCode, Time (if applicable);<br/>Status undefined
    Host->>Artefact: send phase-transition carrier
    Note over Artefact: process event<br/>(advance phase / time);<br/>write Status
    Artefact->>Host: same carrier (mutated)
    Note over Host: read Status
```

Single round-trip per event.  The host issues one carrier per phase
transition or time-advance grant; the artefact processes synchronously
and returns Status.

## Status

- Atom composition: defined.
- Jsonnet composition: present (this directory).
- C binding: **not yet**.

## Design-pending

- **Multi-message phase choreography.**  A real lifecycle traverses
  `Bound → Elaborated → Started → ... → Stopped` across multiple
  carriers, with potential conditional branches (Pause/Resume) and
  failure handling.  v0.1 specifies only the per-event request/response;
  the orchestration of those events into a coherent state machine is
  separate work.
- **Time-advance grant negotiation.**  HLA-style TAR/TAG (where
  artefacts request advancement and a coordinator grants up to the
  next event boundary) is the obvious design point.  v0.1 punts:
  `AdvanceTime` is a host-driven grant; `EventBoundary` is an
  artefact-driven notification.  Asynchronous response semantics
  (the artefact may take wall-clock time before responding) are
  not yet specified.
- **psystemc support for mid-elaboration pause.**  The current FSS
  SystemC artefact wrapper runs `sc_start(SC_ZERO_TIME)` straight
  through `before_end_of_elaboration → end_of_elaboration →
  start_of_simulation → first delta` in one monolithic step, leaving
  no window for the host to do binding work.  A `Bound` event
  precedes `Elaborated` in the design, but enforcing that ordering
  requires psystemc support that does not yet exist.
- **Out-of-band stop.**  An artefact may need to signal `Stopped`
  asynchronously (e.g., on internal error).  The relationship between
  host-initiated and artefact-initiated state changes is not yet
  specified.

These items are tracked in any active design-issues log; they're the
substance of the simulation-lifecycle protocol design that this
directory will eventually become.
