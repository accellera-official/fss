// FSS Proof-of-Concept — integration smoke test (capability-driven instance
// assignment). Requires the PoC's zenoh-router and one participant process per
// design/capabilities/*.json file already running (e.g. `npm run poc:start` from the
// repo root) — this is an end-to-end check against the live system, not a unit test.
//
// Rather than hardcoding a topology and expected resolutions here, this test loads the
// same design/ directory the backend and frontend do (see design/README.md) and derives
// what it should see by replaying the backend's own resolution rule (§6.3: explicit
// `instance` wins outright; otherwise highest-`priority` participant whose
// `participant_type` matches the node's `type` wins) against the design's own capability
// files — so the test stays correct if design/ changes, instead of silently testing a
// stale fixture.
import { Config, Session, type Sample } from "@eclipse-zenoh/zenoh-ts";
import { readFileSync, readdirSync } from "node:fs";
import path from "node:path";
import { DESIGN_DIR, CONFIG, LOCATOR } from "./config";
import { decodeEnvelope } from "./wire";
import type { Topology, TopologyNode, TopologyEnvelope } from "../standard/fss/policy/topology/v1/topology";
import type { Capability } from "../standard/fss/policy/capability/v1/capability";
import type { Resolution, AssignmentEnvelope } from "../standard/fss/policy/assignment/v1/assignment";
import type { RunState, TelemetryEnvelope } from "../standard/fss/policy/telemetry/v1/telemetry";
import type { CommandType, ControlEnvelope } from "../standard/fss/policy/control/v1/control";
import type { PhaseEnvelope } from "../standard/fss/policy/phase/v1/phase";
import type { TransactionEnvelope } from "../standard/fss/policy/transaction/v1/transaction";

// Intersection of `Partial<Envelope<K, T>>`s (not a union — see backend/participant.ts's
// own AnyEnvelope comment) so every policy key is optional on one flat type.
type AnyEnvelope = Partial<TopologyEnvelope> &
  Partial<AssignmentEnvelope> &
  Partial<TelemetryEnvelope> &
  Partial<ControlEnvelope> &
  Partial<PhaseEnvelope> &
  Partial<TransactionEnvelope>;

const TIMEOUT_MS = 8000;

function fail(message: string): never {
  console.error(`FAIL: ${message}`);
  process.exit(1);
}

const KEY = CONFIG.policyKey;
const topology = JSON.parse(readFileSync(path.join(DESIGN_DIR, "topology.json"), "utf-8")) as Topology;
const capabilities = readdirSync(path.join(DESIGN_DIR, "capabilities"))
  .filter((file) => file.endsWith(".json"))
  .map((file) => JSON.parse(readFileSync(path.join(DESIGN_DIR, "capabilities", file), "utf-8")) as Capability);

/** Mirrors backend/participant.ts's resolveNodes(): explicit instance wins outright;
 * otherwise every node of a given type left to auto-resolve is matched one-to-one
 * against every candidate capability of that type (§6.3's "multiple participants
 * advertise the same type" row) — priority descending/participant_id ascending as the
 * candidate tiebreaker, node id ascending for the same determinism on the node side —
 * rather than every same-typed node piling onto whichever single candidate ranks
 * highest. Unlike the backend, a node whose rank exceeds the available candidates fails
 * the test outright rather than resolving to "unresolved": this test only asserts against
 * design/'s current shipped content, so a node with no possible resolution at all means
 * the design and capabilities directories have drifted out of sync with each other, not a
 * scenario this test is meant to tolerate. */
// "auto" is a reserved alias for null (§4.2, table 3) — mirrors backend/participant.ts's
// own isAutoInstance().
function expectedResolutions(nodes: TopologyNode[]): Map<string, { participantId: string; resolution: Resolution }> {
  const autoNodesByType = new Map<string, TopologyNode[]>();
  for (const node of nodes) {
    if (node.instance && node.instance !== "auto") continue;
    const list = autoNodesByType.get(node.type) ?? [];
    list.push(node);
    autoNodesByType.set(node.type, list);
  }
  for (const list of autoNodesByType.values()) list.sort((a, b) => a.id.localeCompare(b.id));

  const candidatesByType = new Map<string, Capability[]>();
  for (const capability of capabilities) {
    const list = candidatesByType.get(capability.participant_type) ?? [];
    list.push(capability);
    candidatesByType.set(capability.participant_type, list);
  }
  for (const list of candidatesByType.values()) {
    list.sort((a, b) => b.priority - a.priority || a.participant_id.localeCompare(b.participant_id));
  }

  const resolved = new Map<string, { participantId: string; resolution: Resolution }>();
  for (const node of nodes) {
    if (node.instance && node.instance !== "auto") {
      resolved.set(node.id, { participantId: node.instance, resolution: "explicit" });
      continue;
    }
    const candidates = candidatesByType.get(node.type) ?? [];
    const rank = autoNodesByType.get(node.type)!.findIndex((n) => n.id === node.id);
    const winner = candidates[rank];
    if (!winner) {
      fail(
        `design/topology.json node "${node.id}" (type "${node.type}", auto-resolve rank ${rank}) has no matching ` +
          `capability in design/capabilities/ — nothing would ever resolve it`,
      );
    }
    resolved.set(node.id, { participantId: winner.participant_id, resolution: "auto" });
  }
  return resolved;
}

const expectedByNode = expectedResolutions(topology.nodes);
const expectedParticipantIds = new Set([...expectedByNode.values()].map((e) => e.participantId));

const session = await Session.open(new Config(LOCATOR));

// participant_ids seen announcing fss/phase/simulation, latest run_state reported per
// participant (node_id was removed from the telemetry schema — it's static deployment
// info, not runtime observability, see the API changes note), and node_id -> resolved
// {participant_id, resolution} seen in assignment — what we're asserting against below.
const phaseRunning = new Set<string>();
const runStateByParticipant = new Map<string, RunState>();
const assignmentByNode = new Map<string, { participantId: string | null; resolution: Resolution }>();
// edge_id -> wire encodings actually observed
// for it (a `Set`, not a single value — a real deploy could mix JSON and CBOR per edge,
// each initiator choosing independently, see participant.ts's TRANSACTION_ENCODING). Uses
// decodeEnvelope() (backend/wire.ts) below rather than a hardcoded JSON.parse, precisely so
// this test proves delivery under whichever encoding the live participants actually chose
// instead of assuming one.
const transactionEncodingsByEdge = new Map<string, Set<string>>();

await session.declareSubscriber(KEY, {
  handler: (sample: Sample) => {
    const msg = decodeEnvelope(sample) as AnyEnvelope;
    if (msg.phase && msg.phase.phase === "fss/phase/simulation") {
      phaseRunning.add(msg.phase.participant_id);
    }
    if (msg.telemetry && msg.telemetry.run_state) {
      runStateByParticipant.set(msg.telemetry.participant_id, msg.telemetry.run_state);
    }
    if (msg.assignment && "node_id" in msg.assignment) {
      assignmentByNode.set(msg.assignment.node_id, {
        participantId: msg.assignment.participant_id,
        resolution: msg.assignment.resolution,
      });
    }
    if (msg.transaction) {
      const encodings = transactionEncodingsByEdge.get(msg.transaction.edge_id) ?? new Set<string>();
      encodings.add(sample.encoding().toString());
      transactionEncodingsByEdge.set(msg.transaction.edge_id, encodings);
    }
  },
});

const topologyId = `graph-smoke-${Date.now()}`;

/** Publishes a `control` request (chapter 10) for this smoke test's own
 * deploy — same envelope shape `frontend/src/control.ts`'s `publishControl()` builds. */
async function publishControl(command: CommandType) {
  const envelope: ControlEnvelope = {
    control: { topology_id: topologyId, request_id: `smoke-${command}-${Date.now()}`, command },
  };
  await session.put(KEY, JSON.stringify(envelope));
}

const topologyEnvelope: TopologyEnvelope = { topology: { ...topology, id: topologyId } };
await session.put(KEY, JSON.stringify(topologyEnvelope));
console.log(
  `published design/topology.json as "${topologyId}" (expecting ` +
    `${[...expectedByNode].map(([nodeId, e]) => `${nodeId}->${e.participantId} (${e.resolution})`).join(", ")})`,
);

// Deploy gates on an explicit start (backend/participant.ts's awaitingStart/
// pendingStart) — nothing reaches fss/phase/simulation without this. Relies on the
// backend's pendingStart queuing to handle this arriving before end_of_elaboration
// quorum completes, so publishing it immediately (rather than waiting) is intentional.
await publishControl("fss/command/start");

function matches(
  a: { participantId: string | null; resolution: Resolution } | undefined,
  participantId: string,
  resolution: Resolution,
) {
  return a?.participantId === participantId && a?.resolution === resolution;
}

/** Polls `predicate` until it's true or `TIMEOUT_MS` elapses, failing loudly (with
 * `describeState()`'s snapshot of everything observed so far) rather than hanging forever
 * — the same shape the original single-stage poll loop used, extracted so each phase-5
 * control stage below (start/pause/resume/stop) can reuse it. */
async function waitUntil(predicate: () => boolean, label: string, describeState: () => string) {
  const deadline = Date.now() + TIMEOUT_MS;
  while (Date.now() < deadline) {
    if (predicate()) return;
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
  await session.close();
  fail(
    `timed out after ${TIMEOUT_MS}ms waiting for: ${label}. ${describeState()}. ` +
      `Is 'npm run poc:start' running from the repo root with participant-cpu0 and participant-modem0 up?`,
  );
}

const describeState = () =>
  `phaseRunning=${[...phaseRunning]}, runStateByParticipant=${JSON.stringify([...runStateByParticipant])}, ` +
  `assignmentByNode=${JSON.stringify([...assignmentByNode])}`;

const allInRunState = (state: RunState) =>
  [...expectedParticipantIds].every((p) => runStateByParticipant.get(p) === state);

await waitUntil(
  () =>
    [...expectedByNode].every(
      ([nodeId, expected]) =>
        phaseRunning.has(expected.participantId) &&
        runStateByParticipant.has(expected.participantId) &&
        matches(assignmentByNode.get(nodeId), expected.participantId, expected.resolution),
    ),
  "every expected node resolved, its participant reached fss/phase/simulation, and reported telemetry",
  describeState,
);
console.log(
  `PASS (start): ${[...expectedByNode].map(([nodeId, e]) => `${nodeId} resolved to ${e.participantId} (${e.resolution})`).join("; ")} — ` +
    `all expected participants (${[...expectedParticipantIds].join(", ")}) reached fss/phase/simulation and reported ` +
    "telemetry under the correct participant_id.",
);

// Pause/resume/stop each only change run_state, never phase (§9.4,
// §10.2) — so unlike the start stage above, these assert purely against telemetry.
await publishControl("fss/command/pause");
await waitUntil(() => allInRunState("fss/runstate/paused"), "every expected participant paused", describeState);
console.log(`PASS (pause): all expected participants (${[...expectedParticipantIds].join(", ")}) reported paused.`);

await publishControl("fss/command/resume");
await waitUntil(() => allInRunState("fss/runstate/running"), "every expected participant resumed", describeState);
console.log(`PASS (resume): all expected participants (${[...expectedParticipantIds].join(", ")}) reported running.`);

// only a boundary edge (its two endpoints
// resolving to different participants) ever synchronizes at all (quantumBound stays
// Infinity otherwise, see participant.ts's own comment on it), so that's the only kind of
// edge this asserts transaction delivery for — a topology with none is a legitimate case,
// not a failure, and simply isn't asserted against.
const boundaryEdgeIds = topology.edges
  .filter((e) => expectedByNode.get(e.initiator)?.participantId !== expectedByNode.get(e.target)?.participantId)
  .map((e) => e.id);
if (boundaryEdgeIds.length > 0) {
  await waitUntil(
    () => boundaryEdgeIds.every((id) => (transactionEncodingsByEdge.get(id)?.size ?? 0) > 0),
    "at least one transaction observed per boundary edge",
    () => `${describeState()}, transactionEncodingsByEdge=${JSON.stringify([...transactionEncodingsByEdge].map(([id, s]) => [id, [...s]]))}`,
  );
  console.log(
    `PASS (transaction): observed a transaction for every boundary edge (${boundaryEdgeIds.join(", ")}) — ` +
      `encoding(s) seen: ${[...transactionEncodingsByEdge].map(([id, s]) => `${id}=${[...s].join("|")}`).join(", ")}.`,
  );
} else {
  console.log("SKIP (transaction): topology has no boundary edges, nothing to synchronize/transact over.");
}

await publishControl("fss/command/stop");
await waitUntil(() => allInRunState("fss/runstate/stopped"), "every expected participant stopped", describeState);
console.log(`PASS (stop): all expected participants (${[...expectedParticipantIds].join(", ")}) reported stopped.`);

await session.close();
process.exit(0);
