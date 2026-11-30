// FSS Proof-of-Concept — encoding-agnostic envelope encode/decode. Wire encoding is
// transport/binding-defined, never part of the schema itself (architecture doc §2.1,
// §3.3) — this PoC binding supports both JSON (the default for every policy per Part B
// §14.1 table 13) and CBOR (this PoC's chosen encoding for `transaction`, for compactness
// under high frequency), selectable per publish call. That makes it possible for
// different participants to choose differently for the edges they each initiate (see
// FSS_TRANSACTION_ENCODING in participant.ts) — a future deploy could even mix both on
// the same shared key at once, since §15.2's Encoding metadata resolves the
// discrimination per-message, independent of what any other participant chose.
import { Encoding, type Sample } from "@eclipse-zenoh/zenoh-ts";
import { Encoder } from "cbor-x";

export type WireEncoding = "json" | "cbor";

// useRecords: false keeps this standard, conformant RFC 8949 CBOR (not cbor-x's own
// non-standard "record" extension) — required for genuine interoperability with any
// other CBOR decoder, not just this same library round-tripping its own output.
const cbor = new Encoder({ useRecords: false, mapsAsObjects: true });

// JSON has no native 64-bit integer type — a `bigint` (transaction/v1/transaction.ts's
// own `TlmGenericPayload.address`, a `uint64`) throws `JSON.stringify` outright. This pair
// round-trips one through JSON as a tagged `{ "$bigint": "<decimal>" }` object (a string,
// not a number: JSON numbers are IEEE-754 doubles and would silently lose the same
// precision right back) instead of losing it. Only exercised in `"json"` mode — CBOR
// (this PoC's `transaction` default) round-trips `bigint` natively via its own 8-byte
// integer form (see cbor-x's own encode/decode of values outside safe-integer range).
// Exported so any other JSON.stringify() of `transaction` data (e.g. a debug log) can
// stay bigint-safe without duplicating this.
export function bigintReplacer(_key: string, value: unknown): unknown {
  return typeof value === "bigint" ? { $bigint: value.toString() } : value;
}
function bigintReviver(_key: string, value: unknown): unknown {
  if (value && typeof value === "object" && "$bigint" in value) return BigInt((value as { $bigint: string }).$bigint);
  return value;
}

export function encodeEnvelope(envelope: unknown, wireEncoding: WireEncoding): { payload: Uint8Array | string; encoding: Encoding } {
  if (wireEncoding === "cbor") {
    return { payload: cbor.encode(envelope), encoding: Encoding.APPLICATION_CBOR };
  }
  return { payload: JSON.stringify(envelope, bigintReplacer), encoding: Encoding.APPLICATION_JSON };
}

/**
 * Decodes an incoming envelope, resolving §3.3's "extractability" requirement via
 * Zenoh's own Encoding metadata (§15.2) rather than a framing prefix: CBOR only when the
 * sample is explicitly tagged `application/cbor`; JSON otherwise. This covers every other
 * policy in this PoC, whether they set `application/json` explicitly or leave the
 * encoding unset (Zenoh's own generic default) — both decode as JSON text here.
 */
export function decodeEnvelope(sample: Sample): unknown {
  if (sample.encoding().toString() === Encoding.APPLICATION_CBOR.toString()) {
    return cbor.decode(sample.payload().toBytes());
  }
  return JSON.parse(sample.payload().toString(), bigintReviver);
}
