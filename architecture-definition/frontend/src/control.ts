// FSS Proof-of-Concept: coordinated run control.
// The `control` policy (architecture doc chapter 10): a request, never itself evidence
// that a transition occurred (§10.1/§10.3) — each simulation node decides locally
// whether/when to honor it and reports the outcome through `phase`/`telemetry` instead.
// This view only ever publishes intent, exactly like `topology.ts`'s `publishTopology()`;
// it never subscribes back to `control` itself, since there's nothing to render from it.
import { Session } from "@eclipse-zenoh/zenoh-ts";
import type { Control, CommandType, ControlEnvelope } from "../../standard/fss/policy/control/v1/control";
import { loadKeyConfiguration } from "./design";

export type { CommandType };

export async function publishControl(session: Session, topologyId: string, command: CommandType) {
  const { policyKey } = await loadKeyConfiguration();
  const control: Control = { topology_id: topologyId, request_id: crypto.randomUUID(), command };
  const envelope: ControlEnvelope = { control };
  await session.put(policyKey, JSON.stringify(envelope));
}
