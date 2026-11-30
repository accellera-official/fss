// FSS standard, v1 — phase policy (architecture doc chapter 9, Schema definition 7).
import type { Envelope } from "../../message/v1/message";

/** `$phase-type` (chapter 9.3). This PoC uses only the canonical anchors — no
 * application-defined sub-phase indices — and `paused`/`resumed` have no phase
 * transition of their own (§9.4): only `run_state` (chapter 11) surfaces them. */
export type PhaseType =
  | "fss/phase/construction"
  | "fss/phase/elaboration"
  | "fss/phase/before_end_of_elaboration"
  | "fss/phase/end_of_elaboration"
  | "fss/phase/start_of_simulation"
  | "fss/phase/simulation"
  | "fss/phase/end_of_simulation"
  | "fss/phase/cleanup"
  | "fss/phase/destruction";

/** Canonical phase index values (chapter 9.3, table 11) — the ordering every participant
 * agrees on for rendezvous purposes (§9.4), regardless of any sub-phase indices in between. */
export const PHASE_INDEX: Record<PhaseType, number> = {
  "fss/phase/construction": 1,
  "fss/phase/elaboration": 100,
  "fss/phase/before_end_of_elaboration": 200,
  "fss/phase/end_of_elaboration": 300,
  "fss/phase/start_of_simulation": 400,
  "fss/phase/simulation": 500,
  "fss/phase/end_of_simulation": 600,
  "fss/phase/cleanup": 700,
  "fss/phase/destruction": 800,
};

/** `phase` (chapter 9.2, Schema definition 7). */
export interface PhaseMessage {
  participant_id: string;
  phase: PhaseType;
  index: number;
  /** Whether this participant has reached `phase` and considers itself ready to proceed past it. */
  ready: boolean;
  /** Whether this is a hard rendezvous point (§9.4): `true` means peers should wait for
   * `ready: true` from every other participant before advancing past it. Set per
   * announcement by the publisher, not fixed by the phase name. */
  gating: boolean;
}

export type PhaseEnvelope = Envelope<"phase", PhaseMessage>;
