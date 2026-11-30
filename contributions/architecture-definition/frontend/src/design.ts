// FSS Proof-of-Concept — design intent, decoupled from the frontend/backend
// implementation (see ../../design/README.md). `design/topology.json` is a plain
// `topology` message payload (architecture doc §4.2), served at /design/topology.json by
// a dev-server middleware (vite.config.ts) so it stays a single source of truth instead
// of being copied into frontend/public/.
import type { Capability } from "../../standard/fss/policy/capability/v1/capability";
import type { LayoutPositions } from "./layout";
import type { Topology } from "../../standard/fss/policy/topology/v1/topology";

/** A `topology-edge.instance`/`medium_id` value (architecture doc §4.2, §6.2) is only
 * ever a symbolic name — resolving it to actual transport parameters is
 * implementation-defined (§4.2). This is that resolution for the Zenoh binding: one
 * locator per named medium. Mirrors `backend/config.ts`'s own `MediumConfig`. */
export interface MediumConfig {
  locator: string;
}

/** `design/config.json` (see its own README) — the deployment's `scope`, every
 * Zenoh key expression built from it, and the named-medium -> locator table, declared
 * once there instead of separately in every file that needs one. `policyKey`/
 * `livelinessKey` match architecture doc §15.1 table 16 exactly; `capabilityQueryKey`
 * and `media` are this PoC's own extensions, not named in the doc. */
export interface KeyConfiguration {
  scope: string;
  policyKey: string;
  livelinessKey: string;
  capabilityQueryKey: string;
  media: Record<string, MediumConfig>;
  /** Whether TelemetryFlow.svelte renders each edge's most recent `transaction`
   * as an inline canvas label — a display preference, not part of the
   * FSS schema, so it lives alongside this PoC's other deployment-wide settings rather
   * than in `topology.json`/`capability.json`. Optional; absent or unset means `false`. */
  showTransactionsOnEdges?: boolean;
}

let keyConfiguration: Promise<KeyConfiguration> | undefined;

/** Cached: every caller across every policy module shares one fetch, done once per tab. */
export function loadKeyConfiguration(): Promise<KeyConfiguration> {
  if (!keyConfiguration) {
    keyConfiguration = fetch("/design/config.json").then((res) => {
      if (!res.ok) throw new Error(`failed to load design configuration: ${res.status} ${res.statusText}`);
      return res.json() as Promise<KeyConfiguration>;
    });
  }
  return keyConfiguration;
}

export async function loadDesignTopology(): Promise<Topology> {
  const res = await fetch("/design/topology.json");
  if (!res.ok) throw new Error(`failed to load design topology: ${res.status} ${res.statusText}`);
  return (await res.json()) as Topology;
}

/** `design/topology-layout.json` — canvas positions (keyed by topology-node id) for the
 * example graph in `design/topology.json`, in the same shape as the `poc/policy/layout`
 * extension (layout.ts) publishes. Application-defined, not part of the FSS schema. */
export async function loadDesignLayout(): Promise<LayoutPositions> {
  const res = await fetch("/design/topology-layout.json");
  if (!res.ok) throw new Error(`failed to load design layout: ${res.status} ${res.statusText}`);
  return (await res.json()) as LayoutPositions;
}

/**
 * Loads every `design/capabilities/*.json` file (the dev-server middleware lists a
 * directory's filenames as JSON — see vite.config.ts). A topology loaded straight from
 * `design/topology.json` can reference port names (`initiatorHandle`/`targetHandle`) that
 * only these files declare, and `capability` is otherwise only learned by subscribing
 * to Zenoh — so without this, a freshly opened tab wouldn't have "seen" that capability
 * yet, ports would fall back to the generic in/out pair, and edges naming real port ids
 * like `ahb0` would have no matching Handle to attach to and simply not render.
 */
export async function loadDesignCapabilities(): Promise<Capability[]> {
  const listRes = await fetch("/design/capabilities/");
  if (!listRes.ok) throw new Error(`failed to list design capabilities: ${listRes.status} ${listRes.statusText}`);
  const files = (await listRes.json()) as string[];
  return Promise.all(
    files.map(async (file) => {
      const res = await fetch(`/design/capabilities/${file}`);
      if (!res.ok) throw new Error(`failed to load design capability ${file}: ${res.status} ${res.statusText}`);
      return (await res.json()) as Capability;
    }),
  );
}
