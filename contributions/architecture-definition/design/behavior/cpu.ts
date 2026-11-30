// design/behavior/cpu.ts — a cpu's local model (see ./types.ts): a TLM-2.0 generic-payload
// initiator (Appendix I.2, §8.3 Example 2) alternating writes between modem0's address
// (0x1000) and modem1's address (0x2000), each carrying a running counter as its payload.
// bus.ts routes purely on this address, never inspects the payload itself.
import type { TransactionBehavior } from "./types";
import { TlmCommand, type TlmGenericPayload } from "../../standard/fss/policy/transaction/v1/transaction";
import type { UInt8 } from "../../types/types";

// address (custom) type is UInt64 (bigint)
export const MODEM0_ADDRESS = 0x1000n;
export const MODEM1_ADDRESS = 0x2000n;

const counterByEdge = new Map<string, UInt8>();

// UInt8: wraps every 256 (setUint8 truncates to its low byte) rather than growing to a
// uint32 — a single-byte payload, not a 4-byte one.
function counterToPayload(counter: UInt8): Uint8Array {
  const bytes = new Uint8Array(1);
  new DataView(bytes.buffer).setUint8(0, counter);
  return bytes;
}

const createTransaction: TransactionBehavior = (edge) => {
  // & 0xff: wraps at 256 rather than growing past what a real UInt8 can hold.
  const counter = ((counterByEdge.get(edge.id) ?? 0) + 1) & 0xff;
  counterByEdge.set(edge.id, counter);
  const address = counter % 2 === 1 ? MODEM0_ADDRESS : MODEM1_ADDRESS;
  // Returned as a literal, not through a `TlmGenericPayload`-typed local: TransactionData's
  // map arm carries an index signature, which a named interface (unlike an object literal
  // checked contextually) doesn't satisfy without also declaring one itself.
  return { command: TlmCommand.write, address, data: counterToPayload(counter) } satisfies TlmGenericPayload;
};

export default createTransaction;
