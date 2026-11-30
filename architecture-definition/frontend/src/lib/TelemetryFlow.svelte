<script lang="ts">
  import { onMount } from "svelte";
  import { SvelteFlow, Background, Controls, Panel, useSvelteFlow, type Edge, type Connection } from "@xyflow/svelte";
  import SimNode from "./SimNode.svelte";
  import EdgeDialog from "./EdgeDialog.svelte";
  import NodeDialog from "./NodeDialog.svelte";
  import Toolbar from "./Toolbar.svelte";
  import { connectSession, subscribeTelemetry, setTelemetryLogging, type OnTelemetry } from "../telemetry";
  import { publishTopology, subscribeTopology } from "../topology";
  import { publishControl, type CommandType } from "../control";
  import { publishLayout, subscribeLayout, type LayoutPositions, type LayoutMessage } from "../layout";
  import { subscribeAssignment, type OnAssignment } from "../assignment";
  import { subscribeCapability, type OnCapability } from "../capability";
  import { subscribeTransaction, type OnTransaction } from "../transaction";
  import { loadDesignCapabilities, loadDesignLayout, loadDesignTopology, loadKeyConfiguration } from "../design";
  import { DEFAULT_MEDIUM_ID } from "../medium";
  import { bigintReplacer } from "../wire";
  import type { Topology } from "../../../standard/fss/policy/topology/v1/topology";
  import type { Capability } from "../../../standard/fss/policy/capability/v1/capability";
  import type { TransactionData } from "../../../standard/fss/policy/transaction/v1/transaction";
  import type { SimFlowNode, SimEdgeData } from "./types";

  /** A `transaction-data` (§8.2) value, rendered compactly for an inline edge label — a
   * structured payload (e.g. design/behavior/cpu.ts's own TLM-2.0 `tlm-generic-payload`,
   * §8.3) renders as its full JSON, a scalar/`bstr` as itself, so this covers all of the
   * shapes the schema allows rather than assuming a bare number. */
  function formatTransactionData(data: TransactionData): string {
    if (data instanceof Uint8Array) return `${data.length}B`;
    // bigintReplacer: a nested `bigint` (e.g. Appendix I.2's `tlm-generic-payload.address`,
    // a uint64) throws JSON.stringify outright otherwise — see ../wire.ts's own comment.
    if (typeof data === "object") return JSON.stringify(data, bigintReplacer);
    return String(data);
  }

  /** Edge visual props derived from *all* of an edge's current data at once — resolution
   * (§6.2, table 5/6) for styling, and the latest `transaction` (chapter 8, roadmap phase
   * 7) for the inline label, the edge's own analogue to SimNode.svelte's inline
   * `t = {sim_time_sec}s` telemetry readout. Recomputed from the full `data` object, never
   * patched in isolation, so an assignment update and a transaction update — which arrive
   * independently and in no particular order — never clobber each other's half of the
   * visual state. */
  function edgeVisualFor(data: SimEdgeData) {
    const label = showTransactionsOnEdges && data.transaction ? `tx: ${formatTransactionData(data.transaction.data)}` : undefined;
    const labelStyle = label ? "fill:#4b5563;font-size:10px;" : undefined;
    const labelBgStyle = label ? "fill:#fff;fill-opacity:0.8;" : undefined;
    if (data.assignment?.resolution === "unresolved") {
      return { style: "stroke:#c0392b;stroke-width:2;stroke-dasharray:5 3;", label, labelStyle: "fill:#c0392b;font-size:10px;", labelBgStyle };
    }
    return { style: undefined, label, labelStyle, labelBgStyle };
  }

  // the graph is authored here and published as a `topology`
  // message (chapter 4). `type` and `instance` are both plain strings in the schema
  // (§4.2) — a factory key and an optional participant_id override, not a closed set of
  // choices — so both are freely editable per node (see SimNode.svelte) rather than
  // hardcoded. `instance` (intent) is actually resolved against live
  // `capability` by the backend participants, and the *decision* comes back as an
  // `assignment` message (chapter 6) — rendered as-is via `data.assignment`, never
  // computed here (§6.1).
  const DEFAULT_NODE_TYPE = "cpu";

  const btn = "cursor-pointer rounded border border-gray-300 bg-gray-100 px-2.5 py-1.5";
  const btn_dply = "border-green-800 bg-green-800 text-white";

  let { connectionStatus = $bindable("connecting") }: { connectionStatus?: string } = $props();

  let nodes = $state.raw<SimFlowNode[]>([]);
  let edges = $state.raw<Edge<SimEdgeData>[]>([]);
  let nextId = 1;
  let telemetryLoggingEnabled = $state(false);
  // design/config.json's `showTransactionsOnEdges` (see design.ts) — read once at
  // onMount(), before any transaction can arrive to render. Defaults to `false`: this
  // PoC's synthetic transaction traffic is high-frequency and the inline label would
  // otherwise churn on every sync step, cluttering the canvas by default.
  let showTransactionsOnEdges = $state(false);

  // Set when an incoming topology or layout update (from anywhere other than this tab's
  // own Deploy click / drag) differs from what's currently on screen — see the
  // subscribeTopology/subscribeLayout handlers in onMount() below.
  type PendingUpdate = { kind: "topology"; topology: Topology } | { kind: "layout"; layout: LayoutMessage };
  let pendingUpdate = $state<PendingUpdate | null>(null);
  // The topology `id` layout messages are correlated against — see layout.ts. Also
  // scopes an outgoing `control` request to this deploy, and gates the
  // start/pause/resume/stop toolbar buttons: `$state` so those buttons' `disabled` react
  // to it (previously a plain `let`, fine when only read from internal comparisons).
  let currentTopologyId = $state<string | null>(null);
  // The edge currently open in EdgeDialog.svelte (see onedgecontextmenu below), or null
  // when the dialog is closed. EdgeDialog owns the actual draft-editing state; this is
  // just which edge (and where) to show it for.
  let selectedEdge = $state<Edge<SimEdgeData> | null>(null);
  // Where the dialog's own top-left corner is pinned — the right-click position itself,
  // not a computed/centered layout, so it opens exactly where the user right-clicked.
  let edgeDialogPosition = $state({ x: 0, y: 0 });
  // Mirrors selectedEdge/edgeDialogPosition above, for NodeDialog.svelte (see
  // onnodecontextmenu below).
  let selectedNode = $state<SimFlowNode | null>(null);
  let nodeDialogPosition = $state({ x: 0, y: 0 });
  // Latest capability seen per `participant_type` (chapter 5) — used only to render each
  // node with the right number/kind of ports (data.ports), never to compute an assignment.
  const capabilityByType = new Map<string, Capability>();
  const portsFor = (nodeType: string) => capabilityByType.get(nodeType)?.interfaces ?? [];

  function toggleTelemetryLogging() {
    telemetryLoggingEnabled = !telemetryLoggingEnabled;
    setTelemetryLogging(telemetryLoggingEnabled);
  }

  const nodeTypes = { simNode: SimNode };
  // useSvelteFlow() must be called from a component nested inside <SvelteFlow>/
  // <SvelteFlowProvider>, never from the same component instance that renders it.
  const { updateNodeData } = useSvelteFlow<SimFlowNode>();

  let session: Awaited<ReturnType<typeof connectSession>> | undefined;

  /** Converts the current Svelte Flow nodes/edges into chapter-4 `topology` shape. */
  function toTopology(id: string): Topology {
    return {
      id,
      nodes: nodes.map((n) => ({
        id: n.id,
        type: n.data.nodeType,
        // Cast: `data.instance`'s concrete `string | null` type gets widened to
        // `unknown` through xyflow's generic `Node<NodeData>` plumbing combined with
        // SimNodeData's `Record<string, unknown>` index signature.
        instance: n.data.instance as string | null,
      })),
      edges: edges.map((e) => ({
        id: e.id,
        initiator: e.source,
        initiatorHandle: e.sourceHandle ?? "out",
        target: e.target,
        targetHandle: e.targetHandle ?? "in",
        instance: e.data?.instance ?? null,
      })),
    };
  }

  /** Structural equality ignoring the graph-level `id` (a deploy label, not content). */
  function sameStructure(a: Topology, b: Topology): boolean {
    const normalize = (t: Topology) => ({
      nodes: [...t.nodes]
        .map(({ id, type, instance }) => ({ id, type, instance }))
        .sort((x, y) => x.id.localeCompare(y.id)),
      edges: [...t.edges]
        .map(({ id, initiator, initiatorHandle, target, targetHandle, instance }) => ({
          id,
          initiator,
          initiatorHandle,
          target,
          targetHandle,
          instance,
        }))
        .sort((x, y) => x.id.localeCompare(y.id)),
    });
    return JSON.stringify(normalize(a)) === JSON.stringify(normalize(b));
  }

  /** Rebuilds nodes/edges from an incoming topology, preserving position/telemetry for ids that persist. */
  function applyTopology(topology: Topology) {
    const existingById = new Map(nodes.map((n) => [n.id, n]));
    nodes = topology.nodes.map((n, index) => {
      const existing = existingById.get(n.id);
      return {
        id: n.id,
        type: "simNode",
        position: existing?.position ?? { x: 80 + 180 * (index % 4), y: 80 + 140 * Math.floor(index / 4) },
        data: {
          nodeType: n.type,
          instance: n.instance,
          assignment: existing?.data.assignment ?? null,
          ports: portsFor(n.type),
          telemetry: existing?.data.telemetry ?? null,
        },
      };
    });
    const existingEdgeById = new Map(edges.map((e) => [e.id, e]));
    edges = topology.edges.map((e) => {
      const existing = existingEdgeById.get(e.id)?.data;
      const data: SimEdgeData = {
        instance: e.instance,
        assignment: existing?.assignment ?? null,
        transaction: existing?.transaction ?? null,
      };
      return {
        id: e.id,
        source: e.initiator,
        sourceHandle: e.initiatorHandle,
        target: e.target,
        targetHandle: e.targetHandle,
        data,
        ...edgeVisualFor(data),
      };
    });
    currentTopologyId = topology.id;
    pendingUpdate = null;
  }

  function currentPositions(): LayoutPositions {
    const positions: LayoutPositions = {};
    for (const n of nodes) positions[n.id] = { x: n.position.x, y: n.position.y };
    return positions;
  }

  /** True if every position the incoming layout names already matches what's on screen. */
  function samePositions(positions: LayoutPositions): boolean {
    return Object.entries(positions).every(([id, pos]) => {
      const n = nodes.find((n) => n.id === id);
      return !n || (n.position.x === pos.x && n.position.y === pos.y);
    });
  }

  function applyLayout(layout: LayoutMessage) {
    nodes = nodes.map((n) => (layout.positions[n.id] ? { ...n, position: layout.positions[n.id] } : n));
    pendingUpdate = null;
  }

  onMount(() => {
    (async () => {
      // This PoC never exercises the topology pull (§4.5) that would let this view learn
      // an edge's medium before connecting; it always connects to DEFAULT_MEDIUM_ID at
      // startup instead, matching the single edge instance override
      // design/topology.json actually uses (see backend/config.ts's own LOCATOR).
      const { media, showTransactionsOnEdges: configShowTransactionsOnEdges } = await loadKeyConfiguration();
      showTransactionsOnEdges = configShowTransactionsOnEdges ?? false;
      session = await connectSession(media[DEFAULT_MEDIUM_ID].locator);
      connectionStatus = "connected";
      // `node_id` was removed from the telemetry schema (it's static deployment info,
      // not runtime observability) — match a sample to a node via its resolved
      // `assignment.participantId` (chapter 6) instead.
      const onTelemetry: OnTelemetry = (participantId, data) => {
        for (const n of nodes) {
          if (n.data.assignment?.participantId === participantId) {
            updateNodeData(n.id, { telemetry: data });
          }
        }
      };
      await subscribeTelemetry(session, onTelemetry);
      await subscribeTopology(session, (incoming) => {
        // Nothing authored locally yet: reconstruct straight from the bus (§2.5), no
        // conflict possible. Also covers our own Deploy click echoing back — comparing
        // structurally (not by graph id) means that case is a no-op, not a prompt.
        if (nodes.length === 0 || sameStructure(toTopology(incoming.id), incoming)) {
          applyTopology(incoming);
          return;
        }
        pendingUpdate = { kind: "topology", topology: incoming };
      });
      // `poc/policy/layout/v1` (layout.ts): an application-defined extension (§3.2/3.3),
      // not a normative FSS policy — canvas position has no standard representation.
      // Same conflict pattern as topology: a layout matching what's already on screen
      // (including this tab's own drag, echoed back) applies silently; a genuinely
      // different one prompts, rather than silently yanking nodes the user just placed.
      await subscribeLayout(session, (layout) => {
        if (layout.topology_id !== currentTopologyId) return;
        if (samePositions(layout.positions)) {
          applyLayout(layout);
          return;
        }
        pendingUpdate = { kind: "layout", layout };
      });
      // `assignment` (chapter 6): the *decision*, rendered as-is, never computed here
      // (§6.1) — a node-assignment updates that node's data; an edge-assignment (medium
      // resolution) has no topology-node to attach to, so it updates the matching edge's
      // own `data.assignment` instead, most visibly when `resolution === "unresolved"`
      // (edgeVisualFor() above) — the same standardized signal a node's own unresolved
      // assignment already renders via its `resolution` text, just flagged visually here
      // since an edge has no text field to show it in.
      const onAssignment: OnAssignment = (a) => {
        if ("node_id" in a) {
          updateNodeData(a.node_id, { assignment: { participantId: a.participant_id, resolution: a.resolution } });
          return;
        }
        if (a.resolution === "unresolved") {
          // No `reason` field on the wire (§6.2's assignment schema is closed for v1 —
          // see the earlier discussion on standardized error reporting); the flag itself
          // is the standardized part, so that's all there is to log here. The backend's
          // own console.error carries the actual reason.
          console.error(`%c[fss] edge "${a.edge_id}" assignment unresolved`, "color:#c0392b");
        }
        edges = edges.map((e) => {
          if (e.id !== a.edge_id) return e;
          const data: SimEdgeData = {
            ...e.data!,
            assignment: { mediumId: a.medium_id, resolution: a.resolution, quantumSec: a.quantum_sec },
          };
          return { ...e, data, ...edgeVisualFor(data) };
        });
      };
      await subscribeAssignment(session, onAssignment);
      // `transaction`: rendered as-is, same read-only
      // relationship this view already has with `assignment` above — an inline edge
      // label (edgeVisualFor()), the edge's analogue to SimNode.svelte's inline
      // `t = {sim_time_sec}s` telemetry readout.
      const onTransaction: OnTransaction = (t) => {
        edges = edges.map((e) => {
          if (e.id !== t.edge_id) return e;
          const data: SimEdgeData = { ...e.data!, transaction: t };
          return { ...e, data, ...edgeVisualFor(data) };
        });
      };
      await subscribeTransaction(session, onTransaction);
      // `capability` (chapter 5): only consumed here to know how many ports of what kind
      // a node's type has — every node whose `nodeType` matches gets its `data.ports`
      // updated, regardless of whether it's been assigned yet.
      const onCapability: OnCapability = (capability) => {
        capabilityByType.set(capability.participant_type, capability);
        for (const n of nodes) {
          if (n.data.nodeType === capability.participant_type) {
            updateNodeData(n.id, { ports: capability.interfaces ?? [] });
          }
        }
      };
      await subscribeCapability(session, onCapability);
    })().catch((err) => {
      connectionStatus = `error: ${err.message}`;
      console.error(err);
    });

    return () => {
      session?.close();
    };
  });

  function addNode(nodeType: string) {
    let id: string;
    do {
      id = `n${nextId++}`;
    } while (nodes.some((n) => n.id === id));
    const index = nodes.length;
    const resolvedType = nodeType.trim() || DEFAULT_NODE_TYPE;
    nodes = [
      ...nodes,
      {
        id,
        type: "simNode",
        position: { x: 80 + 180 * (index % 4), y: 80 + 140 * Math.floor(index / 4) },
        data: {
          nodeType: resolvedType,
          instance: null,
          assignment: null,
          ports: portsFor(resolvedType),
          telemetry: null,
        },
      },
    ];
  }

  /**
   * `onbeforeconnect`, not `onconnect`: Svelte Flow's own `Handle.svelte` calls
   * `store.addEdge(edge)` with whatever `onbeforeconnect` returns *before* it ever fires
   * `onconnect` — `onconnect` is purely a post-hoc notification, by which point the edge
   * has already been added under Svelte Flow's own default `xy-edge__...` id if nothing
   * else supplied one. A plain `onconnect` handler that itself pushed onto `edges` (the
   * previous shape of this function) was therefore always creating a *second*, duplicate
   * edge on top of the one Svelte Flow already added — invisible for edges loaded from
   * `design/topology.json` (never drag-connected), but real for anything actually drawn
   * on canvas: two edges silently sharing one `edge_id` would make `assignment`/
   * `transaction` routing for it ambiguous. Returning our own id/data here instead means
   * only one edge is ever added.
   */
  function onbeforeconnect(connection: Connection): Edge<SimEdgeData> | false {
    const id = `${connection.source}:${connection.sourceHandle}-${connection.target}:${connection.targetHandle}`;
    if (edges.some((e) => e.id === id)) return false;
    return { id, ...connection, data: { instance: null, assignment: null, transaction: null } };
  }

  /** Opens EdgeDialog.svelte on right-click. Right-click (not plain click) so
   * left-click stays free for Svelte Flow's own selection/drag interactions on the
   * edge. */
  function onedgecontextmenu({ edge, event }: { edge: Edge<SimEdgeData>; event: MouseEvent }) {
    event.preventDefault();
    selectedEdge = edge;
    edgeDialogPosition = { x: event.clientX, y: event.clientY };
  }

  /** Closes the dialog without writing anything back to `edges`. Passed to EdgeDialog as
   * both its Cancel and its outside-click handler. */
  function closeEdgeDialog() {
    selectedEdge = null;
  }

  /** EdgeDialog's Save callback — the actual `edges` mutation, including id-uniqueness
   * validation, stays here since only this component owns `edges`; EdgeDialog itself
   * only ever hands back the draft values the user typed. */
  function saveEdgeDialog(result: { id: string; instance: string | null }) {
    if (!selectedEdge) return;
    const id = selectedEdge.id;
    if (result.id !== id && edges.some((e) => e.id === result.id)) {
      // Edge ids must stay unique (Svelte Flow keys off them, same as a node's own id) —
      // refuse the rename rather than silently merging two edges into one id.
      console.error(`%c[fss] edge id "${result.id}" already in use; keeping "${id}"`, "color:#c0392b");
      closeEdgeDialog();
      return;
    }
    edges = edges.map((e) => (e.id === id ? { ...e, id: result.id, data: { ...e.data!, instance: result.instance } } : e));
    closeEdgeDialog();
  }

  /** Opens NodeDialog.svelte on right-click — mirrors onedgecontextmenu above exactly,
   * same reason (right-click, not plain click, keeps left-click free for Svelte Flow's
   * own selection/drag). */
  function onnodecontextmenu({ node, event }: { node: SimFlowNode; event: MouseEvent }) {
    event.preventDefault();
    selectedNode = node;
    nodeDialogPosition = { x: event.clientX, y: event.clientY };
  }

  /** Closes the dialog without writing anything back to `nodes`. Passed to NodeDialog as
   * both its Cancel and its outside-click handler. */
  function closeNodeDialog() {
    selectedNode = null;
  }

  /** NodeDialog's Save callback — the actual `nodes` mutation, including id-uniqueness
   * validation and fixing up any edge that referenced a renamed node's old id, stays
   * here since only this component owns `nodes`/`edges`; NodeDialog itself only ever
   * hands back the draft values the user typed. */
  function saveNodeDialog(result: { id: string; nodeType: string; instance: string | null }) {
    if (!selectedNode) return;
    const id = selectedNode.id;
    if (result.id !== id && nodes.some((n) => n.id === result.id)) {
      // Node ids must stay unique (Svelte Flow keys off them, same as an edge's own id) —
      // refuse the rename rather than silently merging two nodes into one id.
      console.error(`%c[fss] node id "${result.id}" already in use; keeping "${id}"`, "color:#c0392b");
      closeNodeDialog();
      return;
    }
    nodes = nodes.map((n) =>
      n.id === id
        ? { ...n, id: result.id, data: { ...n.data, nodeType: result.nodeType, instance: result.instance, ports: portsFor(result.nodeType) } }
        : n,
    );
    if (result.id !== id) {
      // A renamed node's id is also whatever any edge's own source/target names it as
      // (chapter 4.2's topology-edge.initiator/target) — left unfixed, that edge would
      // silently point at an id nothing resolves to anymore.
      edges = edges.map((e) => ({
        ...e,
        source: e.source === id ? result.id : e.source,
        target: e.target === id ? result.id : e.target,
      }));
    }
    closeNodeDialog();
  }

  /** Loads `design/topology.json` (design intent, decoupled from this app — see
   * design/README.md) and applies it exactly like a topology arriving from the bus:
   * silently if it matches what's already on screen, via the same conflict dialog
   * otherwise. Doesn't publish anything — that still only happens on Deploy.
   *
   * Also loads `design/capabilities/*.json` straight from disk first: a design topology
   * can reference real port names (e.g. `ahb0`) that only these files declare, and
   * `capability` is otherwise only learned by subscribing to Zenoh — relying on that
   * alone would leave ports at their generic in/out fallback (and the edges referencing
   * real port names invisible) until each participant happens to re-broadcast.
   *
   * Also loads `design/topology-layout.json` and applies it as this graph's canvas
   * positions (application-defined, §3.2/3.3 — same shape `poc/policy/layout/v1` publishes),
   * instead of leaving nodes at applyTopology()'s default left-to-right grid. */
  async function loadTopology() {
    const capabilities = await loadDesignCapabilities();
    for (const capability of capabilities) capabilityByType.set(capability.participant_type, capability);
    const incoming = await loadDesignTopology();
    const layout = await loadDesignLayout();
    if (nodes.length === 0 || sameStructure(toTopology(incoming.id), incoming)) {
      applyTopology(incoming);
      applyLayout({ topology_id: incoming.id, positions: layout });
      return;
    }
    pendingUpdate = { kind: "topology", topology: incoming };
  }

  async function deployTopology() {
    if (!session) return;
    const topology = toTopology(`graph-${Date.now()}`);
    await publishTopology(session, topology);
    currentTopologyId = topology.id;
    // Publish this view's current layout only at deploy time — not on every drag — so
    // any other view picking up the same deploy doesn't have to guess node positions,
    // without flooding the bus on every drag in between deploys.
    await publishLayout(session, topology.id, currentPositions());
  }

  /** Publishes a `control` request (chapter 10) for the currently deployed topology.
   * Intent only (§10.1) — whether/when each simulation node actually honors it (e.g.
   * `start` no-ops on a node that's already running, gated-start design in
   * `backend/participant.ts`) is entirely up to that node, never decided here. */
  async function sendControl(command: CommandType) {
    if (!session || !currentTopologyId) return;
    await publishControl(session, currentTopologyId, command);
  }
</script>

<SvelteFlow bind:nodes bind:edges {nodeTypes} {onbeforeconnect} {onedgecontextmenu} {onnodecontextmenu} fitView fitViewOptions={{ maxZoom: 1.2 }}>
  <Background />
  <Controls />
  <Panel position="top-left">
    <Toolbar
      {telemetryLoggingEnabled}
      deployDisabled={nodes.length === 0}
      controlDisabled={!currentTopologyId}
      onaddnode={addNode}
      onloadtopology={loadTopology}
      ondeploy={deployTopology}
      oncontrol={sendControl}
      ontoggletelemetrylogging={toggleTelemetryLogging}
    />
  </Panel>
</SvelteFlow>

{#if pendingUpdate?.kind === "topology"}
  {@const incoming = pendingUpdate.topology}
  <div class="fixed inset-0 z-[1000] flex items-center justify-center bg-black/40">
    <div class="w-full max-w-[420px] rounded-lg bg-white p-5 font-sans shadow-xl" role="alertdialog" aria-labelledby="update-conflict-title">
      <h2 id="update-conflict-title" class="m-0 mb-2 text-base">Topology update received</h2>
      <p class="mb-4 text-sm leading-relaxed text-gray-600">
        A different topology (<code>{incoming.id}</code>, {incoming.nodes.length} nodes,
        {incoming.edges.length} edges) was just published — it doesn't match what you're
        currently editing here.
      </p>
      <div class="flex justify-end gap-2">
        <button class={btn} onclick={() => (pendingUpdate = null)}>Keep editing</button>
        <button class="{btn} {btn_dply}" onclick={() => applyTopology(incoming)}>Apply update</button>
      </div>
    </div>
  </div>
{:else if pendingUpdate?.kind === "layout"}
  {@const incoming = pendingUpdate.layout}
  <div class="fixed inset-0 z-[1000] flex items-center justify-center bg-black/40">
    <div class="w-full max-w-[420px] rounded-lg bg-white p-5 font-sans shadow-xl" role="alertdialog" aria-labelledby="update-conflict-title">
      <h2 id="update-conflict-title" class="m-0 mb-2 text-base">Layout update received</h2>
      <p class="mb-4 text-sm leading-relaxed text-gray-600">
        A different node layout for the current topology was just published — it doesn't
        match the positions you're currently using here.
      </p>
      <div class="flex justify-end gap-2">
        <button class={btn} onclick={() => (pendingUpdate = null)}>Ignore update</button>
        <button class="{btn} {btn_dply}" onclick={() => applyLayout(incoming)}>Update layout</button>
      </div>
    </div>
  </div>
{/if}

{#if selectedEdge}
  <EdgeDialog edge={selectedEdge} position={edgeDialogPosition} onsave={saveEdgeDialog} oncancel={closeEdgeDialog} />
{/if}

{#if selectedNode}
  <NodeDialog node={selectedNode} position={nodeDialogPosition} onsave={saveNodeDialog} oncancel={closeNodeDialog} />
{/if}
