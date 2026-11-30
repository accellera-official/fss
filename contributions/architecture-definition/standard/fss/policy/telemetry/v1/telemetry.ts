// FSS standard, v1 — telemetry policy (architecture doc chapter 11, Schema definition 9).
import type { Envelope } from "../../message/v1/message";

/** `$run-state-type` (chapter 11.2). */
export type RunState =
  | "fss/runstate/initializing"
  | "fss/runstate/running"
  | "fss/runstate/paused"
  | "fss/runstate/stopped";

/** `telemetry` (chapter 11.2, Schema definition 9). Flat on the envelope — no `data_type`/
 * `data` domain wrapper. `participant_id` and `sim_time_sec` are the only mandatory
 * fields; the rest are optional, so a participant may publish a near-empty message as a
 * lightweight liveness signal (§11.1). */
export interface Telemetry {
  participant_id: string;
  sim_time_sec: number;
  run_state?: RunState;
  active_edge_ids?: string[];
  wall_clock_epoch_ms?: number;
  next_sync_time_sec?: number;
}

export type TelemetryEnvelope = Envelope<"telemetry", Telemetry>;
