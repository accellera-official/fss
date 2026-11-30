<script lang="ts">
  // Top-left toolbar, extracted from TelemetryFlow.svelte. Purely presentational: owns
  // only the new-node-type input's own draft text; every action (add node, load/deploy
  // topology, control commands, telemetry logging toggle) is delegated back to the
  // parent via callback props, since the parent is what actually owns `nodes`/`edges`/
  // the Zenoh session.
  import type { CommandType } from "../control";

  let {
    telemetryLoggingEnabled,
    deployDisabled,
    controlDisabled,
    onaddnode,
    onloadtopology,
    ondeploy,
    oncontrol,
    ontoggletelemetrylogging,
  }: {
    telemetryLoggingEnabled: boolean;
    deployDisabled: boolean;
    controlDisabled: boolean;
    onaddnode: (nodeType: string) => void;
    onloadtopology: () => void;
    ondeploy: () => void;
    oncontrol: (command: CommandType) => void;
    ontoggletelemetrylogging: () => void;
  } = $props();

  // Mirrors TelemetryFlow.svelte's own DEFAULT_NODE_TYPE — the actual "" -> "cpu"
  // fallback lives in the parent's addNode(), this is only the input's initial text.
  let newNodeType = $state("cpu");

  const btn = "cursor-pointer rounded border border-gray-300 bg-gray-100 px-2.5 py-1.5 disabled:cursor-not-allowed disabled:opacity-50";
  const btn_dply = "border-green-800 bg-green-800 text-white";
</script>

<div class="flex gap-2 rounded-md border border-gray-200 bg-white p-1.5">
  <input
    class="nodrag w-24 rounded border border-gray-300 px-2 py-1.5"
    bind:value={newNodeType}
    placeholder="node type"
    aria-label="New node type"
    onkeydown={(e) => e.key === "Enter" && onaddnode(newNodeType)}
  />
  <button class={btn} onclick={() => onaddnode(newNodeType)}>+ Add node</button>
  <button class={btn} onclick={onloadtopology}>Load topology</button>
  <button class="{btn} {btn_dply}" onclick={ondeploy} disabled={deployDisabled}>Deploy topology</button>
  <button class={btn} onclick={() => oncontrol("fss/command/start")} disabled={controlDisabled}>Start</button>
  <button class={btn} onclick={() => oncontrol("fss/command/pause")} disabled={controlDisabled}>Pause</button>
  <button class={btn} onclick={() => oncontrol("fss/command/resume")} disabled={controlDisabled}>Resume</button>
  <button class={btn} onclick={() => oncontrol("fss/command/stop")} disabled={controlDisabled}>Stop</button>
  <button class={btn} onclick={ontoggletelemetrylogging}>
    Telemetry log: {telemetryLoggingEnabled ? "on" : "off"}
  </button>
</div>
