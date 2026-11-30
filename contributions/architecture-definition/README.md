# Federated Simulation Standard - Architecture Definition Proof of Concept

## Prerequisites 

See [`INSTALL.md`](INSTALL.md) for installing Node.js and Zenoh.

## Running the PoC

The services (Zenoh router, two mock backend participants — `cpu0`/`modem0` — and the
frontend) are managed with [pm2](https://pm2.keymetrics.io/) via `ecosystem.config.cjs`.
From the repo directory `architecture-definition`:

```
cd architecture-definition
npm install         # installs pm2 (local devDependency, no global/sudo install needed)
npm run poc:init    # installs frontend and backend
npm run poc:start   # starts zenoh-router, participant-cpu0, participant-modem0, frontend
npm run poc:status  # check status
npm run poc:logs    # tail logs from all of them
npm run poc:stop    # stop all of them
npm run poc:delete  # remove them from pm2's process list entirely
npm run poc:backend-test # test backend
npm run poc:backend-test # test backend
```

### Frontend (UI) + backend test

Open <http://localhost:5173> and F12 to show the console for the logging. Click **Load topology** to load the example graph from
[`design/topology.json`](design/topology.json) (one node explicitly assigned to `cpu0`,
one left to auto-resolve), or build your own: add a couple of nodes and connect them —
one node's type should be `cpu`, the other `modem` (these match what
`participant-cpu0`/`participant-modem0` advertise — see their capability declarations in
[`design/capabilities/`](design/capabilities)). Set the first node's `instance` field to
`cpu0` explicitly; leave the second's blank ("auto") — it should
auto-resolve to `modem0` since that's the only participant advertising that type.
Click **Deploy topology** — each node's `assigned:` line should show the resolved
participant and resolution (`explicit` / `auto`), and `run_state`/`sim_time_sec` should
start updating once a second within a couple of seconds.

### Backend test

To check this end-to-end without the UI (e.g. after changing `participant.ts`), with the
services already running:

```
npm run poc:test-backend
```

Publishes `design/topology.json`, derives the expected resolution for every node from
`design/capabilities/` (mirroring the backend's own resolution rule), and asserts each
node resolves as expected, every expected participant reaches `fss/phase/simulation`, and
telemetry reports under the correct `participant_id` — see `backend/smoke-test.ts`.

A browser-driven analogue of the same check, against the frontend's own toolbar/canvas
instead of the wire protocol directly, also needs the services already running.

### End-to-end test

```
npm run poc:test-e2e
```

Loads/deploys `design/topology.json` and cycles start/pause/resume/stop through the UI,
asserting each node's `assigned:`/run-state text and each edge's resolved (non-error)
styling, plus `design/config.json`'s `showTransactionsOnEdges` toggle — see
`e2e/tests/smoke.spec.ts`.

NOTE: Requires Playwright's own bundled Chromium once: `cd e2e && npx playwright install chromium` (add `--with-deps` if that fails on missing OS-level shared libraries).

### Restart simulation

`npm run poc:restart` is the right way to bounce a service after a config change —
`zenoh-ts`'s `put()` doesn't throw when the underlying WebSocket has dropped, so a
backend left running against a dead session (e.g. after only `zenoh-router` restarts)
will keep logging as if nothing's wrong while actually publishing nowhere.

