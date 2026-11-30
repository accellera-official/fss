// FSS Proof-of-Concept — application-defined extension (architecture doc §3.2 `$$extension`).
// Canvas position has no standard representation: `topology-node` (§4.2) is a logical
// graph description, not a diagram layout, so this registers its own envelope key,
// `layout`, the same way §3.2 Example 1 registers `sensor-config` — not one of the eight
// standard policy keys. Any conformant participant that doesn't recognize this key is
// expected to just ignore it (§3.2) — it carries no information anything other than this
// PoC's own frontend needs.
import { Session, type Sample } from "@eclipse-zenoh/zenoh-ts";
import { Priority, type Envelope } from "../../standard/fss/policy/message/v1/message";
import { loadKeyConfiguration } from "./design";
import { decodeEnvelope } from "./wire";

export interface LayoutPositions {
  [nodeId: string]: { x: number; y: number };
}

export interface LayoutMessage {
  topology_id: string;
  positions: LayoutPositions;
}

export type LayoutEnvelope = Envelope<"layout", LayoutMessage>;

export type OnLayout = (layout: LayoutMessage) => void;

export async function publishLayout(session: Session, topologyId: string, positions: LayoutPositions) {
  const { policyKey } = await loadKeyConfiguration();
  const envelope: LayoutEnvelope = {
    // `qos` is a structured object (§3.2): only `priority` is overridden here — canvas
    // position is the least urgent thing on the bus — `reliability`/`congestion-control`
    // are left unset so they take the standard's own defaults.
    qos: { priority: Priority.dataLow },
    layout: { topology_id: topologyId, positions },
  };
  await session.put(policyKey, JSON.stringify(envelope));
}

export async function subscribeLayout(session: Session, onLayout: OnLayout) {
  const { policyKey } = await loadKeyConfiguration();
  return session.declareSubscriber(policyKey, {
    handler: (sample: Sample) => {
      const msg = decodeEnvelope(sample) as Partial<LayoutEnvelope>;
      if (!msg.layout) return;
      onLayout(msg.layout);
    },
  });
}
