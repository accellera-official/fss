# Design

Design-intent artifacts for this PoC, decoupled from the frontend/backend code that
consumes them: the example graph and the per-participant capability declarations a real
configuration authority would otherwise hand out. Nothing in `backend/` or `frontend/`
hardcodes these values anymore — they're loaded from here at runtime.

- **`topology.json`** — a `topology` message payload (architecture doc §4.2). Loadable
  in the frontend via the "Load topology" toolbar button. Its one edge carries an
  explicit `instance: "zenoh0"` — a symbolic transport-medium name (§4.2), resolved
  against `config.json`'s `media` table below. This PoC only ever has one medium,
  so this doesn't change anything at runtime; it exists so the edge's `instance` field is
  schema-conformant rather than always `null`.
- **`topology-layout.json`** — canvas positions for `topology.json`'s nodes, keyed by
  node id (`{ "<node_id>": { "x": ..., "y": ... } }`). Same shape as the `poc/policy/layout/v1`
  application-defined extension (`frontend/src/layout.ts`) publishes — not part of the
  FSS schema, since canvas position has no standard representation. Applied automatically
  whenever "Load topology" loads `topology.json`.
- **`capabilities/<participant_id>.json`** — a `capability` message payload (§5.2) for
  the participant with that `participant_id`. `backend/participant.ts` reads
  `capabilities/${FSS_PARTICIPANT_ID}.json` at startup and advertises it verbatim.
  `ecosystem.config.cjs` derives its pm2 process list from the filenames in this
  directory, so adding a new file here is enough to add another participant — no config
  change needed.
- **`config.json`** — the deployment's `scope`, the Zenoh key expressions built
  from it, and the named-medium -> transport-parameter table, declared once here instead
  of separately in every backend/frontend file that needs one. `policyKey`
  (`fss/<scope>`) and `livelinessKey` (`fss/<scope>/liveliness`, architecture doc §15.1
  table 16's "backend presence" — each participant's own key is
  `livelinessKey/<participant_id>`) match the doc exactly; `capabilityQueryKey`
  (`fss/<scope>/query/capability`, each participant's own key is
  `capabilityQueryKey/<participant_id>`) is this PoC's own extension, not named in the
  doc, serving a participant's `capability` payload on demand — the "content" half of
  liveliness-based capability propagation (§2.8, table 1).
  `media` is this PoC's resolution of a `topology-edge.instance`/`assignment.medium_id`
  symbolic name to actual transport parameters (§4.2: "resolving the name to actual
  transport parameters ... is implementation-defined") — one Zenoh `locator` per named
  medium. `topology.json`'s edge names `"zenoh0"`; `backend/config.ts` and
  `frontend/src/medium.ts` both resolve that same name from here, so every process
  connects to the same Zenoh router without hardcoding its address more than once.
  `transactionEncoding` (`"json"` or `"cbor"`, optional, defaults to `"cbor"`) is the wire
  encoding every participant in this deployment uses for `transaction` messages it
  initiates (architecture doc §8.1, §14.1/table 13's own CBOR recommendation).
  `showTransactionsOnEdges` (optional, defaults to `false`)
  is a frontend-only display preference (`frontend/src/design.ts`, `TelemetryFlow.svelte`):
  whether to render each edge's most recent `transaction` as an inline canvas label. Off by
  default since this PoC's synthetic transaction traffic is high-frequency and would
  otherwise churn the label on every sync step.
