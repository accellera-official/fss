// FSS Proof-of-Concept: dynamic, capability-driven instance
// assignment. The `capability` policy (architecture doc chapter 5): what a participant
// declares itself able to host, including its port `interfaces` (§5.2) — used here only
// to render each node with the right number/kind of ports, never to compute an
// assignment (that stays the backend's job, per §6.1/§2.5).
//
// Liveliness-based propagation, mirroring backend/participant.ts:
// presence (a liveliness token per participant_id) and content (a queryable reply serving
// that participant's own capability) are separate concerns. A plain pub/sub subscriber
// declared after a participant's one-shot broadcast already happened would simply never
// see it — a real bug this PoC hit earlier. A liveliness subscriber declared with
// `history: true` instead gets a synthesized "alive" notification for every token that
// already existed, so a browser tab opened after every backend already discovers them all.
import { ReplyError, SampleKind, type Reply, type Sample, type Session } from "@eclipse-zenoh/zenoh-ts";
import type { Capability, CapabilityEnvelope } from "../../standard/fss/policy/capability/v1/capability";
import { loadKeyConfiguration } from "./design";

export type OnCapability = (capability: Capability) => void;

export async function subscribeCapability(session: Session, onCapability: OnCapability) {
  const { livelinessKey, capabilityQueryKey } = await loadKeyConfiguration();
  return session.liveliness().declareSubscriber(`${livelinessKey}/*`, {
    history: true,
    handler: (sample: Sample) => {
      const participantId = sample.keyexpr().toString().split("/").pop()!;
      if (sample.kind() === SampleKind.DELETE) {
        console.log(`%c[fss] liveliness lost: ${participantId}`, "color:#888");
        return; // no ports to retract on this side
      }
      console.log(`%c[fss] liveliness alive: ${participantId}`, "color:#888");
      void session.get(`${capabilityQueryKey}/${participantId}`, {
        handler: (reply: Reply) => {
          const result = reply.result();
          if (result instanceof ReplyError) {
            console.log(`%c[fss] capability query failed: ${participantId}`, "color:#888", result.payload().toString());
            return;
          }
          const envelope = JSON.parse(result.payload().toString()) as CapabilityEnvelope;
          console.log(`%c[fss] capability (via query)`, "color:#888", envelope.capability);
          onCapability(envelope.capability);
        },
      });
    },
  });
}
