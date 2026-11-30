// FSS standard, v1 — capability policy (architecture doc chapter 5, Schema definition 3).
import type { Envelope } from "../../message/v1/message";

/** `$port-type` (chapter 5.2). */
export type PortType = "fss/porttype/initiator" | "fss/porttype/target";

/** `transaction-field-descriptor` (chapter 8.2, Schema definition 6) — one field within a
 * `transaction-layout` value. */
export interface TransactionFieldDescriptor {
  name: string;
  type: TransactionDataType;
  /** Byte offset within a shared memory region — physical layout only (§8.2). */
  offset?: number;
  /** Byte length within that region. */
  length?: number;
}

/** `transaction-layout` (chapter 8.2, Schema definition 6) — a self-verifying, optionally
 * shared-memory-backed `$transaction-data-type` extension (`$transaction-data-type /=
 * transaction-layout`): a structured shape's field list, name-by-name and type-by-type,
 * cross-checkable at either end rather than trusted from a bare string name alone (§8.3). */
export interface TransactionLayout {
  /** Descriptive label for the shape, not a registered or versioned name. */
  schema: string;
  /** The shared memory region `fields[].offset`/`length` are relative to; present only
   * when at least one field's offset/length is populated (§8.2, Appendix H.3). */
  region?: string;
  fields: TransactionFieldDescriptor[];
}

/** `$transaction-data-type` (chapter 5.2, 8.2) — the twelve FSS-reserved scalar/byte-string
 * names, plus `"tlm/datatype/tlm-generic-payload"` (Appendix I.2), the one application-
 * defined extension value this PoC actually uses, for cpu/bus's TLM-2.0-shaped traffic
 * (transaction/v1/transaction.ts's own `TlmGenericPayload`), and `TransactionLayout` itself
 * (§8.2's `$transaction-data-type /= transaction-layout`). `$transaction-data-type` is a
 * CDDL type socket (`/=`), not a closed enumeration — any other namespaced string would be
 * equally valid, this is just the one this PoC's design/ actually declares. */
export type TransactionDataType =
  | "bool"
  | "int8"
  | "int16"
  | "int32"
  | "int64"
  | "uint8"
  | "uint16"
  | "uint32"
  | "uint64"
  | "float32"
  | "float64"
  | "bytes"
  | "tlm/datatype/tlm-generic-payload"
  | TransactionLayout;

/** A port declaration inside `capability.interfaces` (chapter 5.2). */
export interface Port {
  name: string;
  type: PortType;
  /** Omitted for a port carrying structured (map/array-shaped) data without a
   * `TransactionLayout` cross-check (§8.3). */
  data_type?: TransactionDataType;
  /** The transport medium this port's `transaction` traffic uses; absent means it uses the
   * medium specified by the participant (§5.2, §6.2). */
  medium?: string;
  /** The simulated-time lookahead bound (sec) this port commits to for edges connecting to
   * it, when hosted by a different participant than its peer — bottom-up capacity,
   * reconciled against the peer port's own declared `quantum_sec` to resolve that edge's
   * effective lookahead bound (§6.2). Absent means this port imposes no lookahead
   * constraint of its own. */
  quantum_sec?: number;
}

/** `capability` (chapter 5.2, Schema definition 3). */
export interface Capability {
  participant_id: string;
  participant_type: string;
  attributes: Record<string, unknown>;
  /** Default construction values for this participant's hostable node type, overridden
   * key by key by `topology.nodes[].params` (§4.2, §5.2). */
  params?: Record<string, unknown>;
  /** Port declarations for this participant's node type — allows pre-validation of
   * topology edges at authoring time. Omitted if the participant declares no ports. */
  interfaces?: Port[];
  priority: number;
}

export type CapabilityEnvelope = Envelope<"capability", Capability>;
