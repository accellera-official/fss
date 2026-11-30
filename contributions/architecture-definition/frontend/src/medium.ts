// FSS Proof-of-Concept — mirrors backend/config.ts's own DEFAULT_MEDIUM_ID: the
// `topology-edge.instance`/`assignment.medium_id` value naming this PoC's one and only
// transport medium (architecture doc §4.2, §6.2). See `design/topology.json`'s edge and
// `design/config.json`'s `media` entry, which both frontend and backend resolve
// this same name against.
export const DEFAULT_MEDIUM_ID = "zenoh0";
