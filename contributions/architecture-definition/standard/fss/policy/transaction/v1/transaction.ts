// FSS standard, v1 — edge transaction policy (architecture doc chapter 8, Schema
// definition 6). Deliberately says nothing about wire encoding (§2.1, §3.3): this schema
// describes *what* a transaction carries, never *how* it's put on the wire — that's a
// transport/binding concern, demonstrated but not mandated by Part B §14.1's own choice
// of CBOR (see backend/wire.ts for this PoC's binding, which supports either).
import type { Envelope } from "../../message/v1/message";
import type { TransactionDataType } from "../../capability/v1/capability";
import type { UInt64 } from "../../../../../types/types";

/** `transaction-data` (chapter 8.2, Schema definition 6) — a scalar, byte string, map, or
 * array of the same. `Uint8Array` stands in for CDDL's `bstr`. `bigint` is here because
 * Schema definition 6's `uint64`/`int64` collapse to plain `number` everywhere else in this
 * PoC (a known, accepted precision simplification above `Number.MAX_SAFE_INTEGER`), but
 * Appendix I.2's own `tlm-generic-payload.address` is a genuine 64-bit value (SystemC
 * TLM-2.0's `sc_dt::uint64`) that this PoC represents exactly rather than approximately —
 * see `wire.ts`'s own JSON-mode `bigintReplacer`/`bigintReviver` (CBOR, this PoC's
 * `transaction` default, round-trips `bigint` natively; JSON doesn't). No bare `string`
 * (`tstr`) alternative: Schema definition 6 never allows one at the top level, and
 * `tlm-generic-payload`'s own fields (Appendix I.2) are all numeric/`bstr` now that
 * `command`/`response_status` carry TLM-2.0's enum values as numbers rather than strings. */
export type TransactionData =
  | boolean
  | number
  | bigint
  | Uint8Array
  | { [key: string]: TransactionData }
  | TransactionData[];

/** `transaction` (chapter 8.2, Schema definition 6). */
export interface Transaction {
  edge_id: string;
  /** Names the shape of `data` for this specific message (§8.2, §8.4) — optional; a
   * receiver may also fall back to the port-name/node-type convention (§8.3). */
  data_type?: TransactionDataType;
  data: TransactionData;
}

export type TransactionEnvelope = Envelope<"transaction", Transaction>;

/** `tlm-generic-payload.command` (Appendix I.2) — `tlm::tlm_command`'s own enum values,
 * carried as numbers (`uint8`) rather than strings. */
export const TlmCommand = { read: 0, write: 1, ignore: 2 } as const;
export type TlmCommand = (typeof TlmCommand)[keyof typeof TlmCommand];

/** `tlm-generic-payload.response_status` (Appendix I.2) — `tlm::tlm_response_status`'s own
 * enum values (`int8`, signed: every error value is negative). */
export const TlmResponseStatus = {
  ok: 1,
  incomplete: 0,
  genericError: -1,
  addressError: -2,
  commandError: -3,
  burstError: -4,
  byteEnableError: -5,
} as const;
export type TlmResponseStatus = (typeof TlmResponseStatus)[keyof typeof TlmResponseStatus];

/** `tlm-generic-payload` (Appendix I.2) — the SystemC TLM-2.0 generic payload shape for the
 * `"tlm/datatype/tlm-generic-payload"` `$transaction-data-type` extension value
 * (capability/v1/capability.ts's own `TransactionDataType`). `response_status` distinguishes
 * a pass-by-value request (absent) from its response (populated, Appendix H §H.4) — the
 * byte-enable/streaming-width/DMI fields a fuller binding might add (Appendix H) aren't
 * modeled by this PoC. */
export interface TlmGenericPayload {
  command: TlmCommand;
  /** `uint64` (SystemC TLM-2.0's own `sc_dt::uint64` address type) — `UInt64`
   * (types/types.ts), not `number`, since a real 64-bit address can exceed
   * `Number.MAX_SAFE_INTEGER`. */
  address: UInt64;
  data: Uint8Array;
  response_status?: TlmResponseStatus;
}
