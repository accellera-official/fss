// FSS standard, v1 — time advancement policy (architecture doc chapter 7, Schema definition 5).
import type { Envelope } from "../../message/v1/message";

/** `time` (chapter 7.2, Schema definition 5). Deliberately phrased as "the next point at
 * which this participant might affect a peer," not "the next event," so it applies
 * equally to a discrete-event kernel's next scheduled event, a continuous solver's next
 * macro-step boundary, or any other stepping discipline's next checkpoint. */
export interface TimeMessage {
  participant_id: string;
  next_sync_time_sec: number;
}

export type TimeEnvelope = Envelope<"time", TimeMessage>;
