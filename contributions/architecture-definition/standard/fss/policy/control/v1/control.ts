// FSS standard, v1 — control policy (architecture doc chapter 10, Schema definition 8).
import type { Envelope } from "../../message/v1/message";

/** `$command-type` (chapter 10.2). */
export type CommandType =
  | "fss/command/start"
  | "fss/command/pause"
  | "fss/command/resume"
  | "fss/command/stop";

/** `control` (chapter 10.2, Schema definition 8) — a request, never itself evidence that a
 * transition occurred (§10.3): each simulation node decides locally whether/when to honor
 * it and reports the outcome through `phase`/`telemetry` instead. */
export interface Control {
  topology_id: string;
  request_id: string;
  command: CommandType;
}

export type ControlEnvelope = Envelope<"control", Control>;
