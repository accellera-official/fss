// FSS PoC — the `design/behavior/<participant_type>.ts` contract.
// Mirrors `design/capabilities/<participant_id>.json`'s role (design intent
// handed to a participant at runtime, kept out of backend/) for the one thing a JSON
// capability declaration can't express: the actual local model behind an edge a
// participant initiates. Keyed by `capability.participant_type`, not participant_id —
// every instance of a given type runs the same local model, same as every `cpu` sharing
// one capability shape. Loaded on demand by `backend/participant.ts`'s loadBehavior(),
// only for a participant that actually initiates at least one edge (a type with no
// initiator ports, e.g. this PoC's `modem`, never needs a behavior file at all).
import type { TopologyEdge } from "../../standard/fss/policy/topology/v1/topology";
import type { TransactionDataType } from "../../standard/fss/policy/capability/v1/capability";
import type { TransactionData } from "../../standard/fss/policy/transaction/v1/transaction";

/**
 * The most recent `transaction.data` this participant has observed on each of its own
 * *target* ports (keyed by port name, §5.2's port-name convention — not by edge_id, since
 * a behavior shouldn't need to know the topology's own edge ids), populated by
 * backend/participant.ts's subscriber as messages arrive. Lets a routing model (e.g.
 * design/behavior/bus.ts) decide what to send on one initiator edge based on what it most
 * recently received on a target edge. Absent until at least one transaction has actually
 * arrived on that port. Values only ever settle at most one sync step late relative to the
 * initiator edge being computed right now (delivery is only ordered per §7.2's barrier, not
 * synchronized within a step) — an acceptable staleness for this PoC's own simple routing.
 */
export interface TransactionContext {
  receivedByPort: ReadonlyMap<string, TransactionData>;
}

/**
 * Produces the next `transaction.data` (chapter 8.2) for one edge this participant
 * initiates — called once per sync step, per initiator edge (backend/participant.ts's
 * publishPendingTransactions()), standing in for whatever a genuine SystemC model
 * (chapter 18) would actually compute. Any state across calls (e.g. a running counter) is
 * the module's own closure state, keyed by `edge.id` — a participant type that initiates
 * more than one edge (e.g. a bus with several downstream ports) keeps them independent.
 *
 * Returning `undefined` means this edge has nothing to send this sync step at all — no
 * `transaction` is published for it, distinct from actively sending a `TLM_IGNORE_COMMAND`
 * (design/behavior/bus.ts uses that instead when it does still want to say "nothing for
 * this port right now," e.g. because a routing table has no entry for a port at all).
 */
export type TransactionBehavior = (
  edge: TopologyEdge,
  dataType: TransactionDataType | undefined,
  context: TransactionContext,
) => TransactionData | undefined;
