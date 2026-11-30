// design/behavior/bus.ts — a bus's local model (see ./types.ts): a TLM-2.0 generic-payload
// router (Appendix I.2, §8.3 Example 2). Routes whatever it most recently received on its
// own target port ("ahb0", cpu.ts's own edge) to whichever of its initiator ports owns the
// received address, relaying the payload unchanged — the counter itself is cpu.ts's own
// state, this participant never invents one. An initiator edge whose address isn't the one
// currently addressed — including one with no entry in ADDRESS_BY_INITIATOR_PORT at all —
// returns undefined instead (see ./types.ts's own TransactionBehavior comment): nothing is
// published for that edge this step, rather than fabricating a TLM_IGNORE_COMMAND.
import type { TransactionBehavior } from "./types";
import { TlmCommand, type TlmGenericPayload } from "../../standard/fss/policy/transaction/v1/transaction";
import { MODEM0_ADDRESS, MODEM1_ADDRESS } from "./cpu";
import type { UInt64 } from "../../types/types";

// This bus's own routing table (§5.2's port-name convention): which of its initiator
// ports (design/capabilities/bus0.json's ahb2/ahb3) owns which downstream address. A
// bus-specific decision, same as a real address decoder's map would be, not something
// derivable from topology.json alone.
const ADDRESS_BY_INITIATOR_PORT: Record<string, UInt64> = {
  ahb2: MODEM0_ADDRESS,
  ahb3: MODEM1_ADDRESS,
};
// The target port a cpu-facing write is expected to arrive on (design/capabilities/
// bus0.json's own ahb0) — matches cpu.ts's own edge's targetHandle in design/topology.json.
const UPSTREAM_PORT = "ahb0";

const createTransaction: TransactionBehavior = (edge, _dataType, context) => {
  const received = context.receivedByPort.get(UPSTREAM_PORT) as TlmGenericPayload | undefined;
  const routedAddress = ADDRESS_BY_INITIATOR_PORT[edge.initiatorHandle];
  if (received && received.address === routedAddress) {
    return { command: TlmCommand.write, address: received.address, data: received.data } satisfies TlmGenericPayload;
  }
};

export default createTransaction;
