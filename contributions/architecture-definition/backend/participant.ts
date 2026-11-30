// FSS Proof-of-Concept: dynamic, capability-driven instance assignment.
//
// Stands in for a SystemC participant until chapter 18's adapter exists. Each process
// represents exactly one fixed participant (`FSS_PARTICIPANT_ID`/`FSS_PARTICIPANT_TYPE`)
// — per §5.2, "a given participant hosts exactly one topology node" — but
// which participant hosts which topology node is not decided solely by an explicit
// `instance` string: every participant advertises its `capability` (chapter 5), and a
// node left `instance: null` is auto-resolved against whichever known participant's
// `participant_type` matches, using `priority` as a tiebreaker (chapter 6, §15.3's
// decentralized-bidding idea, propagated via Zenoh liveliness rather than a bidding
// query/reply round trip — see the liveliness-based capability propagation section
// below). An explicit `instance` still wins outright (§6.1) regardless of type.
import { Config, Session, SampleKind, ReplyError, type Sample, type Query, type Reply } from "@eclipse-zenoh/zenoh-ts";
import { readFileSync } from "node:fs";
import { pathToFileURL } from "node:url";
import path from "node:path";
import { DEFAULT_MEDIUM_ID, DESIGN_DIR, CONFIG, LOCATOR } from "./config";
import type { Topology, TopologyNode, TopologyEdge, TopologyEnvelope } from "../standard/fss/policy/topology/v1/topology";
import type { Capability, CapabilityEnvelope, TransactionDataType } from "../standard/fss/policy/capability/v1/capability";
import type { Resolution, EdgeResolution, AssignmentEnvelope } from "../standard/fss/policy/assignment/v1/assignment";
import { PHASE_INDEX, type PhaseType, type PhaseEnvelope } from "../standard/fss/policy/phase/v1/phase";
import type { RunState, TelemetryEnvelope } from "../standard/fss/policy/telemetry/v1/telemetry";
import type { Control, ControlEnvelope } from "../standard/fss/policy/control/v1/control";
import type { TimeEnvelope } from "../standard/fss/policy/time/v1/time";
import type { Transaction, TransactionData, TransactionEnvelope } from "../standard/fss/policy/transaction/v1/transaction";
import { encodeEnvelope, decodeEnvelope, bigintReplacer, type WireEncoding } from "./wire";
import type { TransactionBehavior, TransactionContext } from "../design/behavior/types";

// Discriminates an incoming envelope by which single policy key it carries (chapter 3.2)
// instead of a `policy` string field — see `Envelope<K, T>` (standard/.../message.ts).
// An intersection of `Partial<Envelope<K, T>>`s (not a union — `Partial` of a union only
// keeps keys common to every member) so every policy key is optional on one flat type.
type AnyEnvelope = Partial<TopologyEnvelope> &
  Partial<CapabilityEnvelope> &
  Partial<AssignmentEnvelope> &
  Partial<PhaseEnvelope> &
  Partial<ControlEnvelope> &
  Partial<TelemetryEnvelope> &
  Partial<TimeEnvelope> &
  Partial<TransactionEnvelope>;

const MY_PARTICIPANT_ID = process.env.FSS_PARTICIPANT_ID ?? "cpu0";
const PUBLISH_TELEMETRY_INTERVAL_SEC = 1; // in sec
const QUORUM_POLL_MS = 200;
// `transaction` (chapter 8): the wire encoding this participant uses for
// every `transaction` it initiates (§8.1's "egress half"), declared in design/config.json
// (deployment intent, like every other setting there) rather than an env var — §14.1/
// table 13 only recommends CBOR for `transaction` (every other policy stays JSON, see
// publishJson() below), it doesn't mandate it, and §15.2's Encoding metadata resolves the
// discrimination per-message anyway, so nothing stops a future design/config.json from
// naming a different encoding per participant if that becomes worth modeling explicitly.
const TRANSACTION_ENCODING: WireEncoding = CONFIG.transactionEncoding ?? "cbor";
// Stands in for the local computation a real simulation kernel would spend advancing one
// quantum-sized step (chapter 7.3) — this mock backend has no actual work to do per step,
// so without some pacing the lock-step loop below would spin as fast as the network
// round-trip allows, flooding the medium with `time` announcements far faster than this
// PoC's console/telemetry cadence is meant to demonstrate.
const SYNC_STEP_DELAY_MS = 1000;

function sleep(ms: number): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

/** The reserved `"auto"` string is equivalent to `null` on both `topology-node.instance`
 * and `topology-edge.instance` (§4.2, table 3) — an explicit request to auto-resolve,
 * spelled out rather than left implicit, distinct from any other non-null string, which
 * is always taken as a literal, explicit override. */
const AUTO_INSTANCE = "auto";
function isAutoInstance(instance: string | null): boolean {
  return instance === null || instance === AUTO_INSTANCE;
}

// Design intent (participant_type, attributes, priority, and port `interfaces`, §5.2) is
// deliberately kept out of this file — it's read from ../design/capabilities/<id>.json,
// the same way a real configuration authority would hand a participant its own
// capability declaration rather than having it hardcoded into the implementation.
function loadCapability(participantId: string): Capability {
  const file = path.join(DESIGN_DIR, "capabilities", `${participantId}.json`);
  const raw = readFileSync(file, "utf-8");
  return JSON.parse(raw) as Capability;
}

const KEY = CONFIG.policyKey;

// Liveliness-based capability propagation: presence and content are
// two separate concerns on separate keys. A liveliness token only ever announces "this
// participant_id exists"; the actual capability payload is served on demand by a
// queryable at a per-participant key, fetched via a Zenoh `get()` once a peer's token is
// observed. This replaces a one-shot pub/sub broadcast, which a subscriber declared after
// the broadcast already happened would simply never see — a real bug this PoC hit
// earlier, since Zenoh doesn't replay history to a plain subscriber. A liveliness
// subscriber declared with `history: true` (below) instead receives synthesized "alive"
// notifications for every token declared before it existed, so a late subscriber still
// discovers every participant already running.
function livelinessKey(participantId: string): string {
  return `${CONFIG.livelinessKey}/${participantId}`;
}
function capabilityQueryKey(participantId: string): string {
  return `${CONFIG.capabilityQueryKey}/${participantId}`;
}

function telemetryEnvelope(runState: RunState, simTimeSec: number): TelemetryEnvelope {
  return {
    telemetry: {
      participant_id: MY_PARTICIPANT_ID,
      run_state: runState,
      active_edge_ids: [],
      wall_clock_epoch_ms: Date.now(),
      sim_time_sec: simTimeSec,
      // The actual most recently announced `time` barrier (chapter 7.2), not a fake
      // offset — absent (no `time` announced yet, e.g. still elaborating) falls back to
      // the current sim time itself.
      next_sync_time_sec: timeIndexByParticipant.get(MY_PARTICIPANT_ID) ?? simTimeSec,
    },
  };
}

function phaseEnvelope(phase: PhaseType, ready: boolean, gating: boolean): PhaseEnvelope {
  return {
    phase: { participant_id: MY_PARTICIPANT_ID, phase, index: PHASE_INDEX[phase], ready, gating },
  };
}

function timeEnvelope(nextSyncTimeSec: number): TimeEnvelope {
  return { time: { participant_id: MY_PARTICIPANT_ID, next_sync_time_sec: nextSyncTimeSec } };
}

/** Publishes a `time` advancement announcement (chapter 7.2) and self-seeds
 * `timeIndexByParticipant`'s own entry immediately, not waiting on the pub/sub round
 * trip — mirrors `publishPhase()`'s own self-seeding of `phaseIndexByParticipant`. */
async function publishTime(nextSyncTimeSec: number) {
  timeIndexByParticipant.set(MY_PARTICIPANT_ID, nextSyncTimeSec);
  await publishJson(timeEnvelope(nextSyncTimeSec));
}

const MY_CAPABILITY = loadCapability(MY_PARTICIPANT_ID);

function capabilityEnvelope(): CapabilityEnvelope {
  return { capability: MY_CAPABILITY };
}

function assignmentEnvelope(nodeId: string, participantId: string | null, resolution: Resolution): AssignmentEnvelope {
  return { assignment: { node_id: nodeId, participant_id: participantId, resolution } };
}

function edgeAssignmentEnvelope(
  edgeId: string,
  mediumId: string | null,
  resolution: EdgeResolution,
  quantumSec?: number,
): AssignmentEnvelope {
  return {
    assignment: { edge_id: edgeId, medium_id: mediumId, ...(quantumSec !== undefined ? { quantum_sec: quantumSec } : {}), resolution },
  };
}

function transactionEnvelope(transaction: Transaction): TransactionEnvelope {
  return { transaction };
}

const session = await Session.open(new Config(LOCATOR));
const publisher = await session.declarePublisher(KEY);

/** Publishes any non-`transaction` envelope as JSON — every policy except `transaction`
 * stays on this PoC's original, un-negotiated default (§14.1/table 13's recommendation,
 * not a hard requirement) since only `transaction` has a reason (frequency, compactness)
 * to pay CBOR's binary-format cost. See TRANSACTION_ENCODING/publishTransaction() for the
 * one policy that doesn't use this. */
async function publishJson(envelope: AnyEnvelope) {
  const { payload, encoding } = encodeEnvelope(envelope, "json");
  await publisher.put(payload, { encoding });
}

/** Publishes one `transaction` (§8.1's "egress half") using this participant's own
 * TRANSACTION_ENCODING — the initiator's choice, independent of whatever encoding the
 * target (or any other participant) uses for edges it initiates. */
async function publishTransaction(transaction: Transaction) {
  const { payload, encoding } = encodeEnvelope(transactionEnvelope(transaction), TRANSACTION_ENCODING);
  await publisher.put(payload, { encoding });
}

console.log(
  `[${MY_PARTICIPANT_ID}] advertising capability (type=${MY_CAPABILITY.participant_type}, priority=${MY_CAPABILITY.priority})`,
);

// Node ids this participant hosts for the current deploy. A `Set`, not a richer per-node
// record: per §5.2, "a given participant hosts exactly one topology node", so there is
// only ever one simulated clock to track (`simTimeSec` below), shared by whatever's here.
let localNodeIds = new Set<string>();
// The current deploy's rendezvous roster (see handleTopology()), kept at module scope so
// SIGINT's end_of_simulation gate can still rendezvous after handleTopology() returns.
let currentExpectedRoster = new Set<string>();

// `transaction` (chapter 8): every edge this participant initiates with a
// successfully resolved medium (§8.1's "egress half") — populated by handleTopology()'s
// edge-medium-resolution loop, read by publishPendingTransactions() each sync step.
let myInitiatorEdges: TopologyEdge[] = [];
// The mirror image: every edge this participant is the *target* of, regardless of medium
// resolution (only the initiator side resolves/publishes a medium, §6.2) — populated
// alongside myInitiatorEdges, read by the transaction subscriber below to know which of
// this participant's own target ports a given edge_id feeds (lastReceivedByTargetHandle),
// for a local model (e.g. design/behavior/bus.ts) that routes based on what it received.
let myTargetEdges: TopologyEdge[] = [];
// The most recent transaction.data observed on each of this participant's own target
// ports, keyed by port name (design/behavior/types.ts's own TransactionContext) — never
// cleared on redeploy along with everything else in handleTopology(): a value here is only
// ever replaced by the next transaction actually observed on that port, same simplification
// as timeIndexByParticipant's own (see its comment).
const lastReceivedByTargetHandle = new Map<string, TransactionData>();

// This participant's own local model (design/behavior/<participant_type>.ts, see its own
// comment) — loaded on first use, not eagerly at module scope, since a participant type
// with no initiator ports (e.g. this PoC's `modem`) never needs one to exist at all.
let myBehavior: TransactionBehavior | undefined;

async function loadBehavior(participantType: string): Promise<TransactionBehavior> {
  const file = path.join(DESIGN_DIR, "behavior", `${participantType}.ts`);
  const module = (await import(pathToFileURL(file).href)) as { default: TransactionBehavior };
  return module.default;
}

// `time` (chapter 7): this participant's own simulated clock, reset to 0
// per deploy (see handleTopology()). Only ever advanced by runTimeSyncLoop() below, gated
// on the conservative lock-step barrier — never a free-running wall-clock increment once
// this participant has at least one boundary edge to synchronize against.
let simTimeSec = 0;
// The minimum resolved `quantum_sec` (§5.2, §6.2) across every boundary edge crossing
// into/out of this participant's own nodes — the lookahead bound the sync loop must
// respect before checking in with peers again (§7.3), computed by logEdgeClassification()
// per deploy from quantumSecByEdge. `Infinity` when this participant has no boundary edge
// with a resolved `quantum_sec` at all — absent means "no lookahead constraint" (§6.2), not
// zero, so such an edge simply doesn't participate in the minimum. runTimeSyncLoop() below
// reads `Infinity` as "nothing to synchronize against" and simply never advances
// `simTimeSec`, rather than free-running or waiting for a value nothing ever supplies.
let quantumBound = Infinity;

// `control` (chapter 10): run-control state, module scope so both
// handleTopology() and the control subscriber below can see/drive it. `currentTopologyId`
// scopes an incoming `control` request to the deploy it names (§10.2's `topology_id`) —
// every other simulation node computes the same scoping independently, no coordinator.
let currentTopologyId: string | null = null;
let runState: RunState = "fss/runstate/initializing";
// True once end_of_elaboration quorum has been reached but `start_of_simulation` hasn't
// been published yet — the new phase-5 gate: deploy no longer auto-continues into the
// run, it holds here until an explicit `fss/command/start` lifts it (see beginSimulation()).
let awaitingStart = false;
// A `start` that arrived before end_of_elaboration quorum was reached — honored the
// instant quorum completes (handleTopology()), so publish order between `topology` and
// `control` (possibly different publishers) doesn't matter.
let pendingStart = false;

// Peer participant_id derivation (§4.1: "each simulation node derives
// peer participant_id values by joining topology and assignment streams locally"). Built
// purely from `assignment` messages actually observed on the bus — self-seeded for this
// participant's own nodes below, and from every other participant's own `assignment`
// publications via the subscriber further down — never recomputed via `resolveNodes()`.
// Distinct from `ownerByNode` (handleTopology(), a separate, already-simplified local
// recompute used only to size the phase-rendezvous roster, §9.4).
const participantByNode = new Map<string, string>();

// Resolved `quantum_sec` (§6.2) per edge_id, derived purely from `assignment` messages
// actually observed on the bus (self-seeded for edges this participant initiates, below;
// from every other participant's own edge-assignment publications via the subscriber
// further down) — mirrors participantByNode exactly, including never being cleared between
// deploys (see its own comment). An edge absent here, or present with `undefined`, both
// mean "no lookahead constraint from this edge" to logEdgeClassification() below; the two
// aren't distinguished.
const quantumSecByEdge = new Map<string, number>();

// Every capability seen so far, including our own (added directly below, not waiting on
// a round trip) — the shared input every participant independently resolves
// auto-instance-assignment against (§6, §15.3's bidding idea, simplified to liveliness
// propagation rather than a bidding query/reply).
const capabilityByParticipant = new Map<string, Capability>();
capabilityByParticipant.set(MY_PARTICIPANT_ID, MY_CAPABILITY);

// Serves this participant's own capability on demand — the "content" half of liveliness-
// based propagation (see the constants above).
await session.declareQueryable(capabilityQueryKey(MY_PARTICIPANT_ID), {
  handler: (query: Query) => {
    void query.reply(query.keyExpr(), JSON.stringify(capabilityEnvelope()));
  },
});

// Announces this participant's presence — the "presence" half. Undeclared automatically
// when the session closes (SIGINT below, or the process dying uncleanly), which is
// exactly what lets peers detect this participant going away (see the liveliness
// subscriber's DELETE handling further down).
await session.liveliness().declareToken(livelinessKey(MY_PARTICIPANT_ID));

// Discovers every other participant's capability: `history: true` also synthesizes an
// "alive" notification for every token that already existed before this subscriber was
// declared, so a participant started after its peers still finds out about them.
await session.liveliness().declareSubscriber(`${CONFIG.livelinessKey}/*`, {
  history: true,
  handler: (sample: Sample) => {
    const participantId = sample.keyexpr().toString().split("/").pop()!;
    if (participantId === MY_PARTICIPANT_ID) return;
    if (sample.kind() === SampleKind.DELETE) {
      capabilityByParticipant.delete(participantId);
      console.log(`[${MY_PARTICIPANT_ID}] participant "${participantId}" liveliness lost; capability withdrawn`);
      return;
    }
    void session.get(capabilityQueryKey(participantId), {
      handler: (reply: Reply) => {
        const result = reply.result();
        if (result instanceof ReplyError) return;
        const envelope = JSON.parse(result.payload().toString()) as CapabilityEnvelope;
        capabilityByParticipant.set(participantId, envelope.capability);
        console.log(
          `[${MY_PARTICIPANT_ID}] discovered capability of "${participantId}" (type=${envelope.capability.participant_type})`,
        );
      },
    });
  },
});

// Latest phase index announced by every participant seen so far (including ourselves) —
// used to detect the elaboration/start_of_simulation rendezvous (§9.4).
const phaseIndexByParticipant = new Map<string, number>();

// Latest `next_sync_time_sec` announced by every participant seen so far (including
// ourselves) — used by waitForTimeBarrier() below (§7.3). Mirrors phaseIndexByParticipant
// exactly, including its own staleness caveat: never cleared between deploys, relying on
// a fresh deploy's own announcements to overwrite a stale entry rather than resetting it
// upfront — a known simplification, not something specific to time sync.
const timeIndexByParticipant = new Map<string, number>();

let deploySeq = 0;
// Created once, on this process's first elaboration, and never cleared again — telemetry
// must keep reporting (e.g. `run_state: stopped`) even once a run has been stopped, not
// go silent, so unlike quorumPoller/timeBarrierPoller this is deliberately NOT touched by
// stopTimers(). Every creation site (handleTopology(), beginSimulation()) guards on
// `!telemetryTimer` so a redeploy or restart reuses the same interval instead of stacking
// an uncancelable duplicate on top of it.
let telemetryTimer: ReturnType<typeof setInterval> | undefined;
let quorumPoller: ReturnType<typeof setInterval> | undefined;
let timeBarrierPoller: ReturnType<typeof setInterval> | undefined;
// Set only while runTimeSyncLoop() is actively looping (§7.3) — both a re-entrancy guard
// (beginSimulation()/resumeRun() calling in while a loop from an earlier start/resume
// hasn't yet noticed a pause is a no-op, since that loop will simply keep going once it
// re-checks `runState`) and something stopRun() can await to know the loop has genuinely
// quiesced before it proceeds to the end_of_simulation rendezvous.
let timeSyncLoopPromise: Promise<void> | undefined;

function stopTimers() {
  if (quorumPoller) clearInterval(quorumPoller);
  if (timeBarrierPoller) clearInterval(timeBarrierPoller);
  quorumPoller = undefined;
  timeBarrierPoller = undefined;
}

async function publishPhase(phase: PhaseType, gating: boolean) {
  phaseIndexByParticipant.set(MY_PARTICIPANT_ID, PHASE_INDEX[phase]);
  console.log(`[${MY_PARTICIPANT_ID}] phase -> ${phase} (gating=${gating})`);
  await publishJson(phaseEnvelope(phase, true, gating));
}

/**
 * Blocks until every participant in `expectedRoster` has announced an `index` at or past
 * `minIndex` (§9.4's rendezvous) — or resolves early (`false`) if a newer deploy
 * supersedes `seq` while waiting, so a redeploy mid-rendezvous doesn't leave two
 * overlapping waits running.
 */
function waitForPhaseQuorum(seq: number, expectedRoster: Set<string>, minIndex: number): Promise<boolean> {
  const quorumReached = () => [...expectedRoster].every((p) => (phaseIndexByParticipant.get(p) ?? 0) >= minIndex);
  if (quorumReached()) return Promise.resolve(true);
  return new Promise<boolean>((resolve) => {
    quorumPoller = setInterval(() => {
      if (seq !== deploySeq) {
        clearInterval(quorumPoller);
        quorumPoller = undefined;
        resolve(false);
        return;
      }
      if (quorumReached()) {
        clearInterval(quorumPoller);
        quorumPoller = undefined;
        resolve(true);
      }
    }, QUORUM_POLL_MS);
  });
}

/**
 * Blocks until every participant in `expectedRoster` has announced a `next_sync_time_sec`
 * at or past `barrier` (§7.3's conservative lock-step: "resolves once the minimum
 * next_sync_time_sec across all known participants meets or exceeds the requested
 * barrier", doc §16 Example 17) — or resolves early (`false`) if a newer deploy
 * supersedes `seq`, *or* `runState` leaves `"running"`, while waiting. That second
 * condition has no equivalent in waitForPhaseQuorum(): pause/stop don't bump `deploySeq`,
 * but must still be able to interrupt an in-flight barrier wait promptly (bounded by
 * `QUORUM_POLL_MS`) rather than blocking on peers that may never catch up — stopRun()
 * awaits `timeSyncLoopPromise` (see runTimeSyncLoop()) before it can proceed.
 */
function waitForTimeBarrier(seq: number, expectedRoster: Set<string>, barrier: number): Promise<boolean> {
  const barrierCleared = () => [...expectedRoster].every((p) => (timeIndexByParticipant.get(p) ?? -Infinity) >= barrier);
  if (barrierCleared()) return Promise.resolve(true);
  return new Promise<boolean>((resolve) => {
    timeBarrierPoller = setInterval(() => {
      if (seq !== deploySeq || runState !== "fss/runstate/running") {
        clearInterval(timeBarrierPoller);
        timeBarrierPoller = undefined;
        resolve(false);
        return;
      }
      if (barrierCleared()) {
        clearInterval(timeBarrierPoller);
        timeBarrierPoller = undefined;
        resolve(true);
      }
    }, QUORUM_POLL_MS);
  });
}

interface Resolved {
  participantId: string;
  resolution: Resolution;
}

/**
 * Resolves every topology node against known capability (chapter 6, §15.3, §6.3's
 * "multiple participants advertise the same type" row). An explicit `instance` always
 * wins (§6.1) regardless of whether that participant's type actually matches — this mock
 * backend doesn't second-guess an explicit override. Otherwise, every node of a given
 * `type` left to auto-resolve is matched one-to-one against every known candidate
 * participant of that type, not all piled onto whichever single candidate ranks highest:
 * candidates are ordered by `priority` descending, `participant_id` ascending as the
 * tiebreaker (§6.3), nodes by `id` ascending for the same determinism, and the two lists
 * zipped index-for-index. A node whose rank exceeds the number of available candidates is
 * `null` (unresolved) rather than reusing an already-assigned participant — §6.3
 * verbatim: "If the number of topology nodes of a given type exceeds the number of
 * available participants of that type, the remaining nodes resolve to unresolved."
 *
 * Every participant computes this identically from the same `topology.nodes` and the
 * same `capabilityByParticipant` (propagated via liveliness) — no coordinator needed,
 * exactly the decentralized-bidding-equivalent principle a single-node resolution always
 * used, just applied across every same-typed node at once instead of one node in
 * isolation (which is all that's needed to guarantee two nodes never collapse onto one
 * participant).
 */
function resolveNodes(nodes: TopologyNode[]): Map<string, Resolved | null> {
  const autoNodesByType = new Map<string, TopologyNode[]>();
  for (const node of nodes) {
    if (!isAutoInstance(node.instance)) continue;
    const list = autoNodesByType.get(node.type) ?? [];
    list.push(node);
    autoNodesByType.set(node.type, list);
  }
  for (const list of autoNodesByType.values()) list.sort((a, b) => a.id.localeCompare(b.id));

  const candidatesByType = new Map<string, Capability[]>();
  for (const capability of capabilityByParticipant.values()) {
    const list = candidatesByType.get(capability.participant_type) ?? [];
    list.push(capability);
    candidatesByType.set(capability.participant_type, list);
  }
  for (const list of candidatesByType.values()) {
    list.sort((a, b) => b.priority - a.priority || a.participant_id.localeCompare(b.participant_id));
  }

  const resolved = new Map<string, Resolved | null>();
  for (const node of nodes) {
    if (!isAutoInstance(node.instance)) {
      resolved.set(node.id, { participantId: node.instance!, resolution: "explicit" });
      continue;
    }
    const candidates = candidatesByType.get(node.type) ?? [];
    const rank = autoNodesByType.get(node.type)!.findIndex((n) => n.id === node.id);
    const winner = candidates[rank];
    resolved.set(node.id, winner ? { participantId: winner.participant_id, resolution: "auto" } : null);
  }
  return resolved;
}

/** The medium a port declares via `capability.interfaces[].medium` (§5.2), or `undefined`
 * if that participant/port is unknown or declares none — "absent means the
 * implementation's default bus" (§5.2), handled by resolveEdgeMedium()'s own fallback. */
function portMedium(participantId: string | undefined, portName: string): string | undefined {
  if (!participantId) return undefined;
  return capabilityByParticipant.get(participantId)?.interfaces?.find((port) => port.name === portName)?.medium;
}

/** The lookahead bound a port declares via `capability.interfaces[].quantum_sec` (§5.2), or
 * `undefined` if that participant/port is unknown or declares none — mirrors portMedium()
 * exactly, one port lookup per resolved field. */
function portQuantumSec(participantId: string | undefined, portName: string): number | undefined {
  if (!participantId) return undefined;
  return capabilityByParticipant.get(participantId)?.interfaces?.find((port) => port.name === portName)?.quantum_sec;
}

type ResolvedMedium =
  | { mediumId: string; resolution: "explicit" | "auto" }
  | { mediumId: null; resolution: "unresolved"; reason: string };

/**
 * Resolves one topology edge's transport medium against known capability (chapter 6.2),
 * mirroring resolveNode()'s own explicit-then-auto shape — with one deliberate
 * divergence: §6.1's "an explicit value is absolute and always wins" is about winning
 * over *auto-resolution* (ambiguity between candidates), not about overriding reality.
 * An explicit `edge.instance` that contradicts what an endpoint's own capability actually
 * declares isn't ambiguity for `explicit` to resolve, it's an inconsistency — unresolved,
 * same as any other conflict in table 6. Absent an explicit override, the two endpoint
 * participants' own `capability.interfaces[].medium` declarations for the connecting
 * ports are matched ("auto") — falling back to this PoC's own `DEFAULT_MEDIUM_ID` when
 * neither declares one, per §5.2's "absent means the implementation's default bus," or
 * unresolved if they declare different media. `ownerByNode` is handleTopology()'s
 * already-resolved node -> participant_id map (this deploy's full resolution, not just
 * this participant's own nodes), so both endpoints' capability can be looked up
 * regardless of who hosts them.
 */
function resolveEdgeMedium(edge: TopologyEdge, ownerByNode: Map<string, string>): ResolvedMedium {
  const initiatorMedium = portMedium(ownerByNode.get(edge.initiator), edge.initiatorHandle);
  const targetMedium = portMedium(ownerByNode.get(edge.target), edge.targetHandle);

  if (!isAutoInstance(edge.instance)) {
    const conflicting = [initiatorMedium, targetMedium].find((m) => m !== undefined && m !== edge.instance);
    if (conflicting !== undefined) {
      return {
        mediumId: null,
        resolution: "unresolved",
        reason: `explicit instance "${edge.instance}" conflicts with a declared capability medium "${conflicting}"`,
      };
    }
    return { mediumId: edge.instance!, resolution: "explicit" };
  }

  if (initiatorMedium && targetMedium && initiatorMedium !== targetMedium) {
    return {
      mediumId: null,
      resolution: "unresolved",
      reason: `initiator declares medium "${initiatorMedium}", target declares "${targetMedium}"`,
    };
  }
  return { mediumId: initiatorMedium ?? targetMedium ?? DEFAULT_MEDIUM_ID, resolution: "auto" };
}

/**
 * Resolves one topology edge's lookahead bound against known capability (§6.2): the more
 * conservative (smaller) of the two endpoint participants' own `capability.interfaces[].
 * quantum_sec` declarations, or that single value if only one endpoint declared one.
 * `undefined` when neither endpoint declared one — §6.2's "the edge carries no lookahead
 * constraint", not an error, unlike an unresolved medium.
 */
function resolveEdgeQuantumSec(edge: TopologyEdge, ownerByNode: Map<string, string>): number | undefined {
  const initiatorQuantum = portQuantumSec(ownerByNode.get(edge.initiator), edge.initiatorHandle);
  const targetQuantum = portQuantumSec(ownerByNode.get(edge.target), edge.targetHandle);
  if (initiatorQuantum !== undefined && targetQuantum !== undefined) return Math.min(initiatorQuantum, targetQuantum);
  return initiatorQuantum ?? targetQuantum;
}

/**
 * Boundary-edge identification, using the peer
 * derivation (§4.1): for every edge crossing into or out of this participant's own
 * nodes, looks up the remote node's `participant_id` via `participantByNode` — the join
 * of `topology.edges[].initiator`/`target` against `assignment.node_id` the doc describes,
 * not a local recompute. Called only after the `end_of_elaboration` quorum (see
 * handleTopology()), the point by which the doc says this derivation should be complete.
 *
 * Also computes the boundary-quantum lookahead bound (§7.3): the minimum
 * *resolved* `quantum_sec` (quantumSecByEdge, §6.2) across every boundary edge found — the
 * bound runTimeSyncLoop() must respect before checking in with peers again. `Infinity` when
 * no boundary edge has a resolved `quantum_sec` at all (no boundary edges, or none of them
 * declared one).
 */
/** This participant's own `data_type` for a port it hosts (§5.3, §8.2) — always looked up
 * against its own capability, since a `transaction` is only ever published by the edge's
 * initiator host (§8.1's "egress half", mirroring resolveEdgeMedium()'s own precedent). */
function myPortDataType(portName: string): TransactionDataType | undefined {
  return MY_CAPABILITY.interfaces?.find((port) => port.name === portName)?.data_type;
}

/** `transaction` (chapter 8): publishes one transaction per edge this
 * participant initiates with a resolved medium (myInitiatorEdges, populated by
 * handleTopology()'s own edge-medium-resolution loop), its `data` computed by this
 * participant's own local model (design/behavior/<participant_type>.ts, loaded on first
 * use here) rather than a value this file invents itself. An edge whose behavior returns
 * `undefined` (design/behavior/types.ts's own TransactionBehavior — "nothing to send this
 * step") is simply skipped, not published as some placeholder value. A behavior that
 * throws instead (e.g. a buffer-size bug in its own payload encoding) is caught and
 * logged per edge, same as a deliberate `undefined` — one participant type's local model
 * misbehaving shouldn't crash this whole process, or the sync loop driving every other
 * edge along with it. Called from runTimeSyncLoop() immediately before publishTime(), per
 * §7.2/§16 Example 17's delivery-ordering: a transaction must reach its target before the
 * time announcement that lets that target step past it.
 */
async function publishPendingTransactions() {
  if (myInitiatorEdges.length === 0) return;
  if (!myBehavior) myBehavior = await loadBehavior(MY_CAPABILITY.participant_type);
  const context: TransactionContext = { receivedByPort: lastReceivedByTargetHandle };
  for (const edge of myInitiatorEdges) {
    const dataType = myPortDataType(edge.initiatorHandle) ?? "uint32";
    let data: TransactionData | undefined;
    try {
      data = myBehavior(edge, dataType, context);
    } catch (err) {
      console.error(`[${MY_PARTICIPANT_ID}]   edge "${edge.id}" behavior threw, skipping this step:`, err);
      continue;
    }
    if (data === undefined) continue;
    await publishTransaction({ edge_id: edge.id, data_type: dataType, data });
  }
}

function logEdgeClassification(topology: Topology, myNodeIds: Set<string>): number {
  let boundaryQuantumBound = Infinity;
  for (const edge of topology.edges) {
    const sourceMine = myNodeIds.has(edge.initiator);
    const targetMine = myNodeIds.has(edge.target);
    if (sourceMine && targetMine) {
      console.log(`[${MY_PARTICIPANT_ID}]   local edge "${edge.id}" (${edge.initiator} -> ${edge.target})`);
    } else if (sourceMine || targetMine) {
      const resolvedQuantumSec = quantumSecByEdge.get(edge.id);
      if (resolvedQuantumSec !== undefined) boundaryQuantumBound = Math.min(boundaryQuantumBound, resolvedQuantumSec);
      const remoteNodeId = sourceMine ? edge.target : edge.initiator;
      const remoteParticipant = participantByNode.get(remoteNodeId) ?? "(unresolved)";
      console.log(
        `[${MY_PARTICIPANT_ID}]   boundary edge "${edge.id}" (${edge.initiator} -> ${edge.target}); ` +
          `remote node "${remoteNodeId}" hosted by "${remoteParticipant}"`,
      );
    }
  }
  return boundaryQuantumBound;
}

async function handleTopology(topology: Topology) {
  const seq = ++deploySeq;
  stopTimers();
  currentTopologyId = topology.id;
  runState = "fss/runstate/initializing";
  awaitingStart = false;
  pendingStart = false;
  simTimeSec = 0;
  quantumBound = Infinity;
  myInitiatorEdges = [];
  myTargetEdges = [];
  // A previous deploy's time-sync loop may still be unwinding in the background (it only
  // notices a redeploy on its own next check, bounded by SYNC_STEP_DELAY_MS/
  // QUORUM_POLL_MS) — reset the tracking unconditionally so THIS deploy's own
  // startTimeSyncLoop() call is never blocked by that stale in-flight promise. The old
  // loop's own `.finally()` (see startTimeSyncLoop()) checks identity before clearing,
  // so it won't clobber whatever gets assigned here once the new deploy actually starts.
  timeSyncLoopPromise = undefined;

  const resolvedByNodeId = resolveNodes(topology.nodes);
  const resolutions = topology.nodes.map((node) => ({ node, resolved: resolvedByNodeId.get(node.id) ?? null }));
  const ownerByNode = new Map<string, string>();
  for (const { node, resolved } of resolutions) {
    if (resolved) ownerByNode.set(node.id, resolved.participantId);
  }
  const mine = resolutions.filter((r) => r.resolved?.participantId === MY_PARTICIPANT_ID);

  if (mine.length === 0) {
    localNodeIds = new Set();
    console.log(`[${MY_PARTICIPANT_ID}] no nodes resolved to this participant in topology "${topology.id}"; idle`);
    return;
  }

  console.log(
    `[${MY_PARTICIPANT_ID}] resolved ${mine.length}/${topology.nodes.length} nodes from topology ` +
      `"${topology.id}" to this participant`,
  );
  const model = new Set<string>();
  for (const { node, resolved } of mine) {
    console.log(
      `[${MY_PARTICIPANT_ID}]   factory: constructing node "${node.id}" (type=${node.type}, ` +
        `resolution=${resolved!.resolution})`,
    );
    model.add(node.id);
    // Self-seeded immediately, not waiting on the pub/sub round trip — mirrors how
    // capabilityByParticipant seeds its own entry directly (see above).
    participantByNode.set(node.id, MY_PARTICIPANT_ID);
    await publishJson(assignmentEnvelope(node.id, MY_PARTICIPANT_ID, resolved!.resolution));
  }
  localNodeIds = model;

  // Edge-medium resolution (chapter 6.2), mirroring the node-instance loop directly
  // above: only the edge's initiator host publishes (§8.1's "egress half" — the natural,
  // decentralized owner of that decision, symmetric with how each participant only
  // publishes assignments for the nodes it itself resolved to). The resolved `medium_id`
  // is then looked up against design/config.json's `media` table (backend/
  // config.ts) to confirm it actually names a known transport, exactly how a node's
  // resolved `participant_id` is only ever a name until matched against real capability.
  for (const edge of topology.edges) {
    if (!model.has(edge.initiator)) continue;
    // Resolved independently of medium (§6.2) — still worth resolving/publishing even on
    // a medium-unresolved edge, so self-seed it below regardless of which branch returns.
    const quantumSec = resolveEdgeQuantumSec(edge, ownerByNode);
    if (quantumSec !== undefined) quantumSecByEdge.set(edge.id, quantumSec);
    const resolved = resolveEdgeMedium(edge, ownerByNode);
    if (resolved.resolution === "unresolved") {
      console.error(`[${MY_PARTICIPANT_ID}]   edge "${edge.id}" unresolved: ${resolved.reason}`);
      await publishJson(edgeAssignmentEnvelope(edge.id, null, "unresolved", quantumSec));
      continue;
    }
    const { mediumId, resolution } = resolved;
    const medium = CONFIG.media[mediumId];
    if (!medium) {
      console.error(`[${MY_PARTICIPANT_ID}]   edge "${edge.id}" unresolved: medium "${mediumId}" not found in config.json`);
      await publishJson(edgeAssignmentEnvelope(edge.id, null, "unresolved", quantumSec));
      continue;
    }
    console.log(
      `[${MY_PARTICIPANT_ID}]   edge "${edge.id}" resolved to medium "${mediumId}" (${resolution}) -> ${medium.locator}` +
        (quantumSec !== undefined ? `, quantum_sec=${quantumSec}` : ""),
    );
    await publishJson(edgeAssignmentEnvelope(edge.id, mediumId, resolution, quantumSec));
    // Only an edge with a genuinely resolved medium is a channel `transaction` traffic can
    // actually flow on — an unresolved edge (handled above) is excluded.
    myInitiatorEdges.push(edge);
  }
  // Every edge this participant is the target of, mirroring the loop above but without a
  // medium-resolution gate — an incoming edge is observed regardless of whether its own
  // initiator ever resolved a medium for it (that's the initiator host's own concern).
  for (const edge of topology.edges) {
    if (model.has(edge.target)) myTargetEdges.push(edge);
  }

  // Expected roster: every participant resolved to at least one node in this deploy —
  // the set that must reach each gate together (§9.4: "every other node currently part
  // of the run"). Every participant computes this identically from the same capability
  // set, so it doesn't matter that each one only publishes assignments for its own nodes.
  // Kept at module scope (currentExpectedRoster) so SIGINT's end_of_simulation gate below
  // can still rendezvous against the same roster after this function has returned.
  const expectedRoster = new Set(ownerByNode.values());
  currentExpectedRoster = expectedRoster;
  console.log('expectedRoster', expectedRoster);
  // Mirrors architecture doc §17 Example 18 exactly: three hard rendezvous points
  // (`gating: true`) — end_of_elaboration, start_of_simulation, end_of_simulation (below,
  // on SIGINT) — each followed by a blocking wait, and every other phase published
  // `gating: false` (observational only, per §9.4's recommended defaults).
  await publishPhase("fss/phase/construction", false);
  await publishPhase("fss/phase/elaboration", false);
  await publishPhase("fss/phase/before_end_of_elaboration", false);
  await publishPhase("fss/phase/end_of_elaboration", true);

  if (!(await waitForPhaseQuorum(seq, expectedRoster, PHASE_INDEX["fss/phase/end_of_elaboration"]))) return;
  console.log(
    `[${MY_PARTICIPANT_ID}] end_of_elaboration quorum reached (${[...expectedRoster].join(", ")})`,
  );

  // Peer participant_id derivation (§4.1) must be complete by now — every participant
  // has published its own assignment(s) at least as early as its own end_of_elaboration
  // announcement above, and quorum just confirmed every expected participant has reached
  // that point too, so participantByNode already reflects every peer this deploy has.
  quantumBound = logEdgeClassification(topology, model);

  // `control` (chapter 10): elaboration no longer auto-continues into
  // the run. Telemetry starts flowing now (reporting `initializing`) so a consumer can
  // already see this participant is alive and waiting, but `start_of_simulation` only
  // gets published once an explicit `fss/command/start` lifts the gate — either already
  // queued (a `start` that arrived before this quorum completed, see handleControl()) or
  // via a future control message.
  awaitingStart = true;
  // Guarded, not unconditional: telemetryTimer is never cleared (see its own comment), so
  // a redeploy reaching this point again must reuse the existing interval rather than
  // starting a second, uncancelable one stacked on top of it.
  if (!telemetryTimer) telemetryTimer = setInterval(telemetryTick, PUBLISH_TELEMETRY_INTERVAL_SEC * 1000);
  console.log(`[${MY_PARTICIPANT_ID}] elaborated; awaiting fss/command/start for topology "${topology.id}"`);
  if (pendingStart) await beginSimulation();
}

/** The free-running telemetry heartbeat. While the time-sync loop is actively hopping
 * (running, with a boundary edge to synchronize against), it publishes telemetry itself,
 * right before each advance (see runTimeSyncLoop()) — telemetry must never be the thing
 * driving simulated-time progress, but nothing stops it from being *driven by* it. This
 * telemetryTick() only fills the gap for every other state that loop doesn't cover: elaborating/
 * awaiting-start, paused, stopped, or an isolated participant with no boundary edges
 * — all of which still need a periodic "I'm alive" signal from somewhere. */
function telemetryTick() {
  if (localNodeIds.size === 0) return;
  if (runState !== "fss/runstate/running") {
    void publishJson(telemetryEnvelope(runState, simTimeSec));
  }
}

/**
 * `time` (chapter 7) with `transaction` (chapter 8): the conservative
 * lock-step loop — mirrors doc §16 Example 17 exactly, including its
 * `publishPendingTransactions` step: propose the next quantum-bounded sync point, wait for every peer in
 * `currentExpectedRoster` to clear it, advance, repeat. Runs only while
 * `runState === "running"` and this deploy is still current; exits cleanly (and lets
 * `timeSyncLoopPromise` resolve) the instant either stops being true, so pauseRun()/
 * stopRun()/a redeploy all just work by flipping state the loop already checks. Also exits
 * (without ever advancing `simTimeSec`) if `quantumBound` is `Infinity` — no boundary edges
 * means nothing to synchronize against (see `quantumBound`'s own comment).
 *
 * Transactions are published immediately before the `time` announcement that lets their
 * target step past them (§7.2/§16's delivery-ordering) — never after, which could let a
 * peer's barrier clear before the transaction it was waiting on has even been sent.
 *
 * Telemetry is published here, once the barrier clears and right before `simTimeSec`
 * actually advances — not on telemetryTick()'s free-running timer, which sits out this state
 * entirely (see its own comment). This keeps telemetry an honest, on-demand report of a
 * transition that already happened, rather than a value telemetry itself could be
 * mistaken for driving.
 */
async function runTimeSyncLoop(seq: number) {
  while (seq === deploySeq && runState === "fss/runstate/running") {
    await sleep(SYNC_STEP_DELAY_MS);
    if (seq !== deploySeq || runState !== "fss/runstate/running" || !Number.isFinite(quantumBound) ) break;
    const target = simTimeSec + quantumBound;
    await publishPendingTransactions();
    await publishTime(target);
    const cleared = await waitForTimeBarrier(seq, currentExpectedRoster, target);
    if (!cleared || seq !== deploySeq) break;
    void publishJson(telemetryEnvelope(runState, simTimeSec));
    simTimeSec = target;
  }
}

/** Starts runTimeSyncLoop() unless one is already in flight (re-entrancy guard — see
 * `timeSyncLoopPromise`'s own comment above). Called from beginSimulation() and
 * resumeRun(); a loop a pause interrupted simply keeps going once resumeRun() flips
 * `runState` back, so this is a no-op in that case, not a second concurrent loop.
 *
 * The `.finally()` only clears `timeSyncLoopPromise` if it's still pointing at *this*
 * loop's own promise — not unconditionally. Without that check, an old deploy's loop
 * (still unwinding in the background — nothing forces it to stop the instant a redeploy
 * happens, only its own next `seq` check does) finishing *after* a newer deploy has
 * already started its own loop would clobber the newer loop's tracking back to
 * `undefined`, silently leaving the guard above thinking no loop is running at all.
 */
function startTimeSyncLoop(seq: number) {
  if (timeSyncLoopPromise) return;
  const loopPromise: Promise<void> = runTimeSyncLoop(seq).finally(() => {
    if (timeSyncLoopPromise === loopPromise) timeSyncLoopPromise = undefined;
  });
  timeSyncLoopPromise = loopPromise;
}

/**
 * Lifts the phase-5 start gate: publishes `start_of_simulation` (gating, per §17 Example
 * 18) and, once every expected participant has rendezvoused there too, `simulation`
 * (non-gating). Also starts the time-sync loop (chapter 7).
 * (non-gating). Called either directly from handleTopology() (a `start` queued while
 * still elaborating) or from handleControl() (a `start` arriving once already elaborated,
 * or re-arming a previously `stop`ped run).
 */
async function beginSimulation() {
  awaitingStart = false;
  pendingStart = false;
  await publishPhase("fss/phase/start_of_simulation", true);
  if (!(await waitForPhaseQuorum(deploySeq, currentExpectedRoster, PHASE_INDEX["fss/phase/start_of_simulation"])))
    return;
  console.log(
    `[${MY_PARTICIPANT_ID}] start_of_simulation quorum reached (${[...currentExpectedRoster].join(", ")}); starting`,
  );
  await publishPhase("fss/phase/simulation", false);
  runState = "fss/runstate/running";
  // Guarded for the same reason as handleTopology()'s own creation site — telemetryTimer
  // is never cleared, so this is normally already a no-op by the time beginSimulation()
  // runs; kept as a defensive fallback, not because anything still clears it.
  if (!telemetryTimer) telemetryTimer = setInterval(telemetryTick, PUBLISH_TELEMETRY_INTERVAL_SEC * 1000);
  startTimeSyncLoop(deploySeq);
}

/** `fss/command/pause` (§10.2): flips `run_state` only — pause/resume have no phase
 * transition to gate at all (§9.4, §10.2), so this never touches `phase`. Silently a
 * no-op if not currently running, per §10.1's "decides locally whether... to honor it".
 * Doesn't touch the time-sync loop directly either — it notices the state flip on its own
 * next check (see runTimeSyncLoop()) and simply stops proposing further advancement. */
function pauseRun() {
  if (runState !== "fss/runstate/running") return;
  runState = "fss/runstate/paused";
  console.log(`[${MY_PARTICIPANT_ID}] paused`);
}

/** `fss/command/resume` (§10.2): the inverse of pauseRun(), same no-phase-transition rule.
 * Re-arms the time-sync loop — startTimeSyncLoop() is a no-op if pauseRun() hasn't
 * actually stopped it yet (still mid-barrier-wait from before the pause). */
function resumeRun() {
  if (runState !== "fss/runstate/paused") return;
  runState = "fss/runstate/running";
  console.log(`[${MY_PARTICIPANT_ID}] resumed`);
  startTimeSyncLoop(deploySeq);
}

/**
 * `fss/command/stop` (§10.2): the same end_of_simulation rendezvous SIGINT already used
 * (§17 Example 18's third hard gate), now reachable mid-run via `control` too, and
 * without exiting the process — `destruction` (and the process exit) remains SIGINT-only,
 * since a stopped run can still be re-armed with a later `start` (see beginSimulation()).
 */
async function stopRun() {
  if (localNodeIds.size === 0 || runState === "fss/runstate/stopped") return;
  stopTimers();
  awaitingStart = false;
  pendingStart = false;
  runState = "fss/runstate/stopped";
  // Ensures the time-sync loop has genuinely quiesced (won't publish anything more)
  // before the end_of_simulation rendezvous below, rather than racing it — the loop
  // notices the `runState` flip above on its own next check and resolves this promise.
  await timeSyncLoopPromise;
  await publishPhase("fss/phase/end_of_simulation", true);
  await waitForPhaseQuorum(deploySeq, currentExpectedRoster, PHASE_INDEX["fss/phase/end_of_simulation"]);
  await publishJson(telemetryEnvelope(runState, simTimeSec));
  console.log(`[${MY_PARTICIPANT_ID}] stopped`);
}

/**
 * Dispatches an incoming `control` request (chapter 10). Scoped to `currentTopologyId`
 * (§10.2's `topology_id`) — every other simulation node computes the same scoping
 * independently, so an in-flight request for a since-superseded deploy is simply ignored,
 * no coordinator needed. `control` is only ever intent (§10.1): this never publishes
 * anything back on the `control` policy itself, only through `phase`/`telemetry` as usual.
 */
async function handleControl(control: Control) {
  if (control.topology_id !== currentTopologyId) return;
  console.log(`[${MY_PARTICIPANT_ID}] control request "${control.request_id}": ${control.command}`);
  switch (control.command) {
    case "fss/command/start":
      if (awaitingStart || runState === "fss/runstate/stopped") await beginSimulation();
      else if (runState === "fss/runstate/initializing") pendingStart = true; // still elaborating
      break;
    case "fss/command/pause":
      pauseRun();
      break;
    case "fss/command/resume":
      resumeRun();
      break;
    case "fss/command/stop":
      await stopRun();
      break;
  }
}

await session.declareSubscriber(KEY, {
  handler: (sample: Sample) => {
    // decodeEnvelope() (backend/wire.ts) resolves JSON vs CBOR from Zenoh's own Encoding
    // metadata (§15.2) — every policy but `transaction` is always JSON (see publishJson()),
    // so this only actually branches to CBOR decoding for a `transaction` a peer published
    // with TRANSACTION_ENCODING set to "cbor".
    const msg = decodeEnvelope(sample) as AnyEnvelope;
    if (msg.phase) {
      phaseIndexByParticipant.set(msg.phase.participant_id, msg.phase.index);
      return;
    }
    if (msg.time) {
      timeIndexByParticipant.set(msg.time.participant_id, msg.time.next_sync_time_sec);
      return;
    }
    if (msg.transaction) {
      // Ingress half (§8.1): decode and observe. This mock backend has no real kernel to
      // hand the payload to, so it's simply logged — a genuine SystemC adapter (chapter
      // 18) would deliver `data` to whatever local model owns the target end of `edge_id`.
      const t = msg.transaction;
      console.log(
        `[${MY_PARTICIPANT_ID}] transaction on edge "${t.edge_id}" (data_type=${t.data_type ?? "(unspecified)"}, ` +
          `encoding=${sample.encoding().toString()}): ${JSON.stringify(t.data, bigintReplacer)}`,
      );
      // Only relevant if this edge actually terminates at one of this participant's own
      // nodes (myTargetEdges) — a bare broadcast bus means every participant observes
      // every transaction, not just the ones addressed to it. Keyed by port name so a
      // local model (design/behavior/<participant_type>.ts) never needs to know edge ids.
      const targetEdge = myTargetEdges.find((edge) => edge.id === t.edge_id);
      if (targetEdge) lastReceivedByTargetHandle.set(targetEdge.targetHandle, t.data);
      return;
    }
    if (msg.assignment) {
      // Peer derivation (§4.1): joins topology.edges against assignment.node_id purely
      // from what's observed on the bus — see participantByNode's own comment above. A
      // node-assignment names a peer to derive; an edge-assignment (§6.2) carries the
      // resolved `quantum_sec` this participant needs for boundary edges it's only the
      // *target* of (an edge's medium/quantum_sec is only ever published by its initiator
      // host, §8.1's "egress half" — see quantumSecByEdge's own comment above).
      const assignment = msg.assignment;
      if ("node_id" in assignment) {
        if (assignment.participant_id) participantByNode.set(assignment.node_id, assignment.participant_id);
      } else if (assignment.quantum_sec !== undefined) {
        quantumSecByEdge.set(assignment.edge_id, assignment.quantum_sec);
      }
      return;
    }
    if (msg.control) {
      void handleControl(msg.control);
      return;
    }
    if (!msg.topology) return;
    void handleTopology(msg.topology);
  },
});

process.on("SIGINT", async () => {
  // Third and last hard rendezvous (§9.4, doc §17 Example 18): gating end_of_simulation on
  // every other participant also having reached it before tearing down. Reuses stopRun()
  // — idempotent if a `fss/command/stop` already got here first — so
  // there's one rendezvous/telemetry implementation instead of two. `destruction` (table
  // 11, 700-899) and the process exit are SIGINT-only: unlike a `control` stop, this really
  // is the end, so `cleanup` (700-799) is skipped entirely, matching Example 18 — this mock
  // backend has no dynamic objects to clear, and the canonical example itself omits it.
  const wasElaborated = localNodeIds.size > 0;
  await stopRun();
  if (wasElaborated) await publishPhase("fss/phase/destruction", false);
  await session.close();
  process.exit(0);
});
