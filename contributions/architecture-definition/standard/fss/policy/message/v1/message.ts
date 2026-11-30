// FSS standard, v1 — message envelope (architecture doc chapter 3, Schema definition 1).
// Every message on the medium is `{ qos?, <policy-key>: <content> }`: the policy is
// identified by which single map key is present, not by a separate `policy` field plus a
// `payload` wrapper. `Envelope<K, T>` below builds that shape for a given policy's
// key/content pair; each policy module instantiates it with its own literal key.

/** `priority` (chapter 3.2) — CDDL group socket mapping names to their wire integer.
 * Default `data` (5). */
export const Priority = {
  realtime: 1,
  interactiveHigh: 2,
  interactiveLow: 3,
  dataHigh: 4,
  data: 5,
  dataLow: 6,
  background: 7,
} as const;
export type Priority = (typeof Priority)[keyof typeof Priority];

/** `reliability` (chapter 3.2), default `bestEffort` (0). */
export const Reliability = { bestEffort: 0, reliable: 1 } as const;
export type Reliability = (typeof Reliability)[keyof typeof Reliability];

/** `congestion-control` (chapter 3.2), default `drop` (0). */
export const CongestionControl = { drop: 0, block: 1 } as const;
export type CongestionControl = (typeof CongestionControl)[keyof typeof CongestionControl];

/** The `qos` object (chapter 3.2). Every field is independently optional and defaults on
 * its own — omitting the whole object, or just one field, both take that field's default. */
export interface Qos {
  priority?: Priority;
  reliability?: Reliability;
  "congestion-control"?: CongestionControl;
}

/** The `message` envelope itself (chapter 3.2, Schema definition 1): `qos` plus exactly
 * one policy key carrying that policy's content. `K` is the literal envelope key
 * (`"topology"`, `"control"`, …, or an application-defined `$$extension` key, see 3.2
 * Example 1); `T` is that policy's concrete content type. */
export type Envelope<K extends string, T> = { qos?: Qos } & Record<K, T>;
