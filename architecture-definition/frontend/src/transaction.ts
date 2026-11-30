// FSS Proof-of-Concept — edge transaction routing (architecture doc
// chapter 8). This view only ever renders it, never initiates one itself — `transaction`
// (table 1) is produced/consumed only by simulation nodes; the frontend just observes
// what's already flowing across an edge, the same read-only relationship it already has
// with `assignment` (see assignment.ts). Uses decodeEnvelope() (./wire.ts) rather than a
// raw JSON.parse, since a `transaction` may be CBOR-encoded (§2.1, §3.3, §15.2,
// `design/config.json`'s `transactionEncoding`) unlike every other policy on this bus.
import { Session, type Sample } from "@eclipse-zenoh/zenoh-ts";
import type { Transaction, TransactionEnvelope } from "../../standard/fss/policy/transaction/v1/transaction";
import { loadKeyConfiguration } from "./design";
import { decodeEnvelope } from "./wire";

export type OnTransaction = (transaction: Transaction) => void;

export async function subscribeTransaction(session: Session, onTransaction: OnTransaction) {
  const { policyKey } = await loadKeyConfiguration();
  return session.declareSubscriber(policyKey, {
    handler: (sample: Sample) => {
      const msg = decodeEnvelope(sample) as Partial<TransactionEnvelope>;
      if (!msg.transaction) return;
      onTransaction(msg.transaction);
    },
  });
}
