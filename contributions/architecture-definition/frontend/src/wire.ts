// FSS Proof-of-Concept — encoding-aware envelope decode. Mirrors backend/wire.ts's own
// decodeEnvelope() exactly (decode-only here: this view never publishes `transaction`,
// so there's no encode side to mirror). Every subscriber on the shared policy key
// receives every envelope published to it, including `transaction`,
// which may be CBOR-encoded (architecture doc §2.1, §3.3, §15.2) — a plain
// `JSON.parse(sample.payload().toString())`, which every subscriber here used before
// `transaction` existed, throws on those bytes. Dispatching off Zenoh's own `Encoding`
// metadata instead of assuming JSON fixes that for every subscriber, not just the one
// that actually wants to render `transaction`.
import { Encoding, type Sample } from "@eclipse-zenoh/zenoh-ts";
import { Decoder } from "cbor-x";

const cbor = new Decoder({ mapsAsObjects: true });

// Mirrors backend/wire.ts's own bigintReplacer/bigintReviver pair (see its own comment):
// JSON has no native 64-bit integer type, so a `transaction` published in `"json"` mode
// round-trips a `bigint` (transaction/v1/transaction.ts's own `TlmGenericPayload.address`)
// through a tagged `{ "$bigint": "<decimal>" }` object instead. CBOR (this PoC's
// `transaction` default) round-trips `bigint` natively and never needs this. Decode-only
// here since this view never publishes `transaction` itself.
function bigintReviver(_key: string, value: unknown): unknown {
  if (value && typeof value === "object" && "$bigint" in value) return BigInt((value as { $bigint: string }).$bigint);
  return value;
}
/** Exported for any other JSON.stringify() of `transaction` data (e.g. an inline canvas
 * label) that needs to stay bigint-safe — see EdgeDialog.svelte/TelemetryFlow.svelte's
 * own formatTransactionData(). */
export function bigintReplacer(_key: string, value: unknown): unknown {
  return typeof value === "bigint" ? { $bigint: value.toString() } : value;
}

export function decodeEnvelope(sample: Sample): unknown {
  if (sample.encoding().toString() === Encoding.APPLICATION_CBOR.toString()) {
    return cbor.decode(sample.payload().toBytes());
  }
  return JSON.parse(sample.payload().toString(), bigintReviver);
}
