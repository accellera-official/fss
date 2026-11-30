import type { Node } from "@xyflow/svelte";
import type { Telemetry } from "../../../standard/fss/policy/telemetry/v1/telemetry";
import type { Resolution, EdgeResolution } from "../../../standard/fss/policy/assignment/v1/assignment";
import type { Port } from "../../../standard/fss/policy/capability/v1/capability";
import type { Transaction } from "../../../standard/fss/policy/transaction/v1/transaction";

export interface SimNodeData extends Record<string, unknown> {
  /** The topology-node `type` (architecture doc §4.2) — a factory key, not a participant identifier. */
  nodeType: string;
  /** Explicit instance override (architecture doc §4.2, §6.1) — a participant_id, or null to auto-resolve. */
  instance: string | null;
  /** The resolved outcome (architecture doc §6.2) — a *decision*, distinct from `instance`'s *intent*. */
  assignment: { participantId: string | null; resolution: Resolution } | null;
  /** Port declarations (architecture doc §5.2) advertised by whichever participant_type matches `nodeType`. */
  ports: Port[];
  telemetry: Telemetry | null;
}

export type SimFlowNode = Node<SimNodeData, "simNode">;

/** `instance` is the edge's own authored intent (architecture doc §4.2) — editable via
 * EdgeDialog.svelte, mirroring how a node's `type`/`instance` are editable directly on its
 * box (SimNode.svelte). `assignment` is the resolved *decision* (§6.2's `edge-assignment`,
 * now also carrying `quantumSec` — a lookahead bound is bottom-up capability, declared by
 * participants themselves, never authored intent, see §5.2/§6.2), rendered as-is (§6.1) —
 * same principle as a node's `data.assignment`, just with no corresponding topology-node to
 * attach to. `null` until the first edge-assignment for this edge id arrives. */
export interface SimEdgeData extends Record<string, unknown> {
  instance: string | null;
  assignment: { mediumId: string | null; resolution: EdgeResolution; quantumSec?: number } | null;
  /** The most recently observed `transaction` for this edge
   * — rendered as-is, same read-only relationship this view already has with
   * `assignment`. `null` until the first one arrives. */
  transaction: Transaction | null;
}
