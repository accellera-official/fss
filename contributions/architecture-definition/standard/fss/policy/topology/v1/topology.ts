// FSS standard, v1 — topology policy (architecture doc chapter 4, Schema definition 2).
import type { Envelope } from "../../message/v1/message";

/** `topology-node` (chapter 4.2). */
export interface TopologyNode {
  id: string;
  type: string;
  /** Explicit instance override (a `participant_id`), or `null` to auto-resolve (§6.1). */
  instance: string | null;
  /** Constructor/parameterization arguments, opaque to the schema itself. */
  params?: Record<string, unknown>;
  /** When present, this node is composite: the `id` of a nested `topology` (§4.4). */
  graph_id?: string;
}

/** `topology-edge` (chapter 4.2). */
export interface TopologyEdge {
  id: string;
  initiator: string;
  initiatorHandle: string;
  target: string;
  targetHandle: string;
  /** Explicit transport medium override (a `medium_id`), or `null` to auto-resolve (§6.1). */
  instance: string | null;
}

/** `topology` (chapter 4.2, Schema definition 2). */
export interface Topology {
  id: string;
  nodes: TopologyNode[];
  edges: TopologyEdge[];
}

export type TopologyEnvelope = Envelope<"topology", Topology>;
