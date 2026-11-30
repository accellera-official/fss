// FSS standard, v1 — assignment policy (architecture doc chapter 6, Schema definition 4).
import type { Envelope } from "../../message/v1/message";

/** How a node's `participant_id` was decided (chapter 6.2, table 5). */
export type Resolution = "explicit" | "auto" | "unresolved" | "delegate";

/** How an edge's `medium_id` was decided (chapter 6.2, table 5) — no `"delegate"`, which
 * only applies to a composite node. */
export type EdgeResolution = "explicit" | "auto" | "unresolved";

/** `node-assignment` (chapter 6.2) — the resolved *decision*, distinct from
 * `topology-node.instance`'s *intent* (§6.1). */
export interface NodeAssignment {
  node_id: string;
  participant_id: string | null;
  resolution: Resolution;
}

/** `edge-assignment` (chapter 6.2) — the resolved transport medium and lookahead bound for
 * an edge's `transaction` traffic, distinct from `topology-edge.instance`'s *intent*
 * (§6.1). Published by the edge's initiator host only (§8.1's "egress half"). */
export interface EdgeAssignment {
  edge_id: string;
  medium_id: string | null;
  /** The lookahead bound (sec) resolved for this edge: the more conservative (smaller) of
   * the two endpoint participants' `capability.interfaces[].quantum_sec` declarations, or
   * that single value if only one endpoint declared one (§5.2). Absent when neither
   * endpoint declared one — the edge carries no lookahead constraint. */
  quantum_sec?: number;
  resolution: EdgeResolution;
}

/** `fss-assignment-policy-v1 = node-assignment / edge-assignment` (chapter 6.2) —
 * distinguished by whether `node_id` or `edge_id` is present. This PoC publishes/consumes
 * both: `NodeAssignment` for instance resolution and `EdgeAssignment` for each edge's
 * resolved medium and `quantum_sec` (backend/participant.ts's edge-medium-resolution loop) —
 * even with a single shared Zenoh medium (§13), `quantum_sec` still needs resolving. */
export type Assignment = NodeAssignment | EdgeAssignment;

export type AssignmentEnvelope = Envelope<"assignment", Assignment>;
