// FSS Proof-of-Concept: user-authored graph, single backend.
// The `topology` policy (architecture doc chapter 4): the simulation view authors this
// as *intent* and publishes it once per deploy; every simulation node reads the same
// message to build its local model (§4.1). `instance` is intent only — it's `assignment`
// (chapter 6) that reports what actually happened.
import { Session, type Sample } from "@eclipse-zenoh/zenoh-ts";
import type { Topology, TopologyEnvelope } from "../../standard/fss/policy/topology/v1/topology";
import { loadKeyConfiguration } from "./design";
import { decodeEnvelope } from "./wire";

export async function publishTopology(session: Session, topology: Topology) {
  const { policyKey } = await loadKeyConfiguration();
  const envelope: TopologyEnvelope = { topology };
  await session.put(policyKey, JSON.stringify(envelope));
}

export type OnTopology = (topology: Topology) => void;

/**
 * Subscribes to the `topology` envelope key on the generic policy key — the
 * simulation-view side of §2.5's "each [view] reconstructing its own view independently
 * from the medium": lets this view pick up a topology deployed from anywhere (another
 * tab, another view, a script), not only ones it published itself.
 */
export async function subscribeTopology(session: Session, onTopology: OnTopology) {
  const { policyKey } = await loadKeyConfiguration();
  return session.declareSubscriber(policyKey, {
    handler: (sample: Sample) => {
      const msg = decodeEnvelope(sample) as Partial<TopologyEnvelope>;
      if (!msg.topology) return;
      onTopology(msg.topology);
    },
  });
}
