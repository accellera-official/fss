// FSS Proof-of-Concept — shared backend config, used by both `participant.ts` and
// `smoke-test.ts` so the Zenoh locator and `design/config.json`'s shape are each
// declared exactly once.
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import path from "node:path";
import type { WireEncoding } from "./wire";

export const DESIGN_DIR = path.join(path.dirname(fileURLToPath(import.meta.url)), "..", "design");

/** `topology-edge.instance`/`assignment.medium_id` value naming this PoC's one and only
 * transport medium (architecture doc §4.2, §6.2) — see `design/topology.json`'s edge and
 * `design/config.json`'s `media` entry below. */
export const DEFAULT_MEDIUM_ID = "zenoh0";

/** A `topology-edge.instance`/`medium_id` value (§4.2, §6.2) is only ever a symbolic
 * name — resolving it to actual transport parameters is implementation-defined (§4.2).
 * This is that resolution for the Zenoh binding: one locator per named medium. */
export interface MediumConfig {
  locator: string;
}

/** `design/config.json` (see its own README): the deployment's `scope`, every
 * Zenoh key expression built from it, and the named-medium -> locator table, declared
 * once there instead of separately in every file that needs one. `policyKey`/
 * `livelinessKey` match architecture doc §15.1 table 16 exactly; `capabilityQueryKey`
 * and `media` are this PoC's own extensions, not named in the doc. */
export interface KeyConfiguration {
  scope: string;
  policyKey: string;
  livelinessKey: string;
  capabilityQueryKey: string;
  media: Record<string, MediumConfig>;
  /** `transaction` (chapter 8): the wire encoding every participant in
   * this deployment uses for `transaction` messages it initiates (§8.1's "egress half").
   * Deployment-wide, like every other setting here, rather than per-participant — §14.1/
   * table 13 only recommends CBOR, it doesn't mandate it (§2.1, §3.3's own point that wire
   * encoding is a transport/binding concern), so this is this deployment's own choice.
   * Optional; absent means `"cbor"` (backend/participant.ts's own default). */
  transactionEncoding?: WireEncoding;
}

export const CONFIG: KeyConfiguration = JSON.parse(
  readFileSync(path.join(DESIGN_DIR, "config.json"), "utf-8"),
);

/** This PoC never exercises the topology pull (§4.5) that would let a participant learn
 * an edge's medium before connecting; it always connects to `DEFAULT_MEDIUM_ID` at
 * startup instead, matching the single edge instance override `design/topology.json`
 * actually uses. `FSS_ZENOH_LOCATOR` remains available to override for local testing. */
export const LOCATOR = process.env.FSS_ZENOH_LOCATOR ?? CONFIG.media[DEFAULT_MEDIUM_ID].locator;
