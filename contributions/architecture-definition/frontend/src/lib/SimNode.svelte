<script lang="ts">
  import { Handle, Position, useSvelteFlow, type NodeProps } from "@xyflow/svelte";
  import type { Port } from "../../../standard/fss/policy/capability/v1/capability";
  import type { SimFlowNode } from "./types";

  let { id, data, selected }: NodeProps<SimFlowNode> = $props();
  // Explicit delete affordance rather than relying on Svelte Flow's default
  // select-then-Backspace behavior, which is easy to miss in a demo UI.
  const { deleteElements } = useSvelteFlow<SimFlowNode>();

  // Ports (architecture doc §5.2): a participant's capability may declare any number of
  // interfaces of either $port-type, not just one in + one out — render exactly as many
  // Handles as declared, split by direction. Before any capability is known for this
  // node's type (or for a custom type nobody's advertised), fall back to a single
  // target/initiator pair so the node is still connectable.
  const FALLBACK_TARGET: Port = { name: "in", type: "fss/porttype/target", data_type: "bytes" };
  const FALLBACK_INITIATOR: Port = { name: "out", type: "fss/porttype/initiator", data_type: "bytes" };
  // `data_type` (§5.2) is either one of the named `$transaction-data-type` strings, or a
  // structured `transaction-layout` value (§8.2) — the latter has no single string form on
  // the wire, so render its own `schema` label here instead.
  function formatDataType(dataType: Port["data_type"]): string | undefined {
    return typeof dataType === "string" ? dataType : dataType?.schema;
  }
  const targetPorts = $derived(
    data.ports.length > 0 ? data.ports.filter((p) => p.type === "fss/porttype/target") : [FALLBACK_TARGET],
  );
  const initiatorPorts = $derived(
    data.ports.length > 0 ? data.ports.filter((p) => p.type === "fss/porttype/initiator") : [FALLBACK_INITIATOR],
  );
  // Ports (both a side's Handle and its label) are centered as a group on the node's own
  // vertical middle — `calc(50% + offset)`, offset 0 for a single port, symmetric
  // +/-PORT_ROW_HEIGHT_PX/2 steps outward for more — rather than spread across the whole
  // node height or anchored below the header: a fixed, literal gap between adjacent
  // ports on the same side, independent of how tall the node happens to be. `min-height`
  // below is what keeps that gap from ever exceeding the node's own rendered height:
  // it grows the node (never shrinks it) exactly enough to fit whichever side has more
  // ports, rather than letting a dense port stack overflow past the node's top/bottom
  // edge or collide with the id/type header or run-state/telemetry footer.
  const PORT_ROW_HEIGHT_PX = 40;
  const maxPorts = $derived(Math.max(targetPorts.length, initiatorPorts.length));
  const minNodeHeightPx = $derived(maxPorts * PORT_ROW_HEIGHT_PX);
  const portTop = (i: number, count: number) => `calc(50% + ${(i - (count - 1) / 2) * PORT_ROW_HEIGHT_PX}px)`;

  const RUN_STATE_CLASSES: Record<string, string> = {
    running: "bg-green-100 text-green-800",
    initializing: "bg-yellow-100 text-yellow-800",
    paused: "bg-orange-100 text-orange-800",
    stopped: "bg-gray-200 text-gray-600",
    unknown: "bg-gray-200 text-gray-600",
  };
  const runState = $derived.by(() => {
    if (!data.telemetry) return { key: "unknown", label: "no telemetry yet" };
    if (!data.telemetry.run_state) return { key: "unknown", label: "no run state" };
    const key = data.telemetry.run_state.replace("fss/runstate/", "");
    return { key, label: key };
  });
</script>

<div
  class="relative flex flex-col items-center justify-between box-border w-60 rounded-lg border bg-white p-2.5 px-3.5 font-sans {selected
    ? 'border-green-600'
    : 'border-gray-400'}"
  style="min-height: {minNodeHeightPx}px"
>
  <button
    class="nodrag absolute -top-2 -right-2 h-[18px] w-[18px] cursor-pointer rounded-full border border-gray-400 bg-white p-0 text-[13px] leading-4 text-gray-600 hover:border-red-800 hover:bg-red-100 hover:text-red-800"
    onclick={() => deleteElements({ nodes: [{ id }] })}
    title="Delete node"
    aria-label="Delete node {id}"
  >
    ×
  </button>
  {#each targetPorts as port, i (port.name)}
    <Handle type="target" position={Position.Left} id={port.name} style="top: {portTop(i, targetPorts.length)}" />
  {/each}
  {#each initiatorPorts as port, i (port.name)}
    <Handle type="source" position={Position.Right} id={port.name} style="top: {portTop(i, initiatorPorts.length)}" />
  {/each}
  <!-- One label per port, pinned to that same port's own Handle position (portTop())
       rather than grouped in a shared row — a target's label sits just to the right of
       its left-edge Handle, an initiator's just to the left of its right-edge one, so
       each label unambiguously belongs to the dot beside it. -->
  {#each targetPorts as port, i (port.name)}
    <span
      class="absolute left-2 -translate-y-1/2 rounded bg-gray-100 px-1.5 py-0.5 text-[10px] text-gray-600"
      style="top: {portTop(i, targetPorts.length)}"
      title={formatDataType(port.data_type)}
    >
      → {port.name}
    </span>
  {/each}
  {#each initiatorPorts as port, i (port.name)}
    <span
      class="absolute right-2 -translate-y-1/2 rounded bg-gray-100 px-1.5 py-0.5 text-[10px] text-gray-600"
      style="top: {portTop(i, initiatorPorts.length)}"
      title={formatDataType(port.data_type)}
    >
      {port.name} →
    </span>
  {/each}

  <div class="mb-1 font-semibold ">{id}</div>
  <div class="mb-1.5 text-xs text-gray-500">{data.nodeType}</div>
  <div class="mb-1.5 text-xs text-gray-500"> ({data.assignment?.participantId ?? "unresolved"})</div>

  <div class="mt-10 inline-block rounded-full px-2 py-0.5 text-xs uppercase {RUN_STATE_CLASSES[runState.key]}">
    {runState.label}
  </div>
  {#if data.telemetry}
    <div class="mt-1 text-xs text-gray-600">t = {data.telemetry.sim_time_sec.toFixed(3)}s</div>
  {/if}
</div>
