// FSS Proof-of-Concept: dynamic, capability-driven instance assignment.
// The `assignment` policy (architecture doc chapter 6): the *decision* a configuration
// authority reaches, distinct from `topology-node.instance`'s *intent* (§6.1). This view
// only ever renders it — "A simulation view renders these fields directly from the two
// schemas; it never computes them locally" (§6.1) — never computes a resolution itself.
import { Session, type Sample } from "@eclipse-zenoh/zenoh-ts";
import type { Assignment, AssignmentEnvelope } from "../../standard/fss/policy/assignment/v1/assignment";
import { loadKeyConfiguration } from "./design";
import { decodeEnvelope } from "./wire";

export type OnAssignment = (assignment: Assignment) => void;

export async function subscribeAssignment(session: Session, onAssignment: OnAssignment) {
  const { policyKey } = await loadKeyConfiguration();
  return session.declareSubscriber(policyKey, {
    handler: (sample: Sample) => {
      const msg = decodeEnvelope(sample) as Partial<AssignmentEnvelope>;
      if (!msg.assignment) return;
      onAssignment(msg.assignment);
    },
  });
}
