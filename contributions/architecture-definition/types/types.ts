// FSS Proof-of-Concept — convenience aliases for the fixed-width unsigned integer CDDL
// scalars named in standard/fss/policy/capability/v1/capability.ts's own
// TransactionDataType ("uint8"/"uint16"/"uint32"/"uint64"). `UInt8`/`UInt16`/`UInt32` are
// plain `number` — every one of those ranges fits safely within it. `UInt64` is `bigint`:
// a real 64-bit value (e.g. transaction/v1/transaction.ts's own
// TlmGenericPayload.address) can exceed Number.MAX_SAFE_INTEGER, which `number` can't
// represent exactly.
export type UInt8 = number;
export type UInt16 = number;
export type UInt32 = number;
export type UInt64 = bigint;
