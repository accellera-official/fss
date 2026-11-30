// FSS Proof-of-Concept: render live telemetry (chapter 11, 19.2).
// Subscribes to the generic policy key (15.1) and hands the `telemetry` envelope key's
// content to a callback keyed by `participant_id` — `node_id` was removed from this
// schema (it's static deployment info from `assignment`, not runtime observability), so
// the UI matches telemetry to a topology node via `data.assignment.participantId`
// (chapter 6) instead.
import { Config, Session, type Sample } from "@eclipse-zenoh/zenoh-ts";
import type { Telemetry, TelemetryEnvelope } from "../../standard/fss/policy/telemetry/v1/telemetry";
import { loadKeyConfiguration } from "./design";
import { decodeEnvelope } from "./wire";

export type OnTelemetry = (participantId: string, data: Telemetry) => void;

// Toggle for the raw per-message DevTools log below. Only gates `telemetry` messages —
// which arrive once per second per node and get noisy fast — not `topology` (or any
// other future policy type), which stays logged unconditionally since it's rare enough
// to always be worth seeing.
let consoleLoggingEnabled = false;

export function setTelemetryLogging(enabled: boolean) {
  consoleLoggingEnabled = enabled;
}

export async function connectSession(locator: string): Promise<Session> {
  return Session.open(new Config(locator));
}

export async function subscribeTelemetry(session: Session, onTelemetry: OnTelemetry) {
  const { policyKey } = await loadKeyConfiguration();
  return session.declareSubscriber(policyKey, {
    handler: (sample: Sample) => {
      const msg = decodeEnvelope(sample) as Partial<TelemetryEnvelope> & Record<string, unknown>;
      const isTelemetry = msg.telemetry !== undefined;
      if (!isTelemetry || consoleLoggingEnabled) {
        const policyKeyName = Object.keys(msg).find((k) => k !== "qos");
        console.log(`%c[fss] ${policyKeyName}`, "color:#888", policyKeyName ? msg[policyKeyName] : msg);
      }
      if (!msg.telemetry) return;
      onTelemetry(msg.telemetry.participant_id, msg.telemetry);
    },
  });
}
