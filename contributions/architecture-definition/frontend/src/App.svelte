<script lang="ts">
  import { SvelteFlowProvider } from "@xyflow/svelte";
  import "@xyflow/svelte/dist/style.css";
  import TelemetryFlow from "./lib/TelemetryFlow.svelte";

  let connectionStatus = $state("connecting");
</script>

<main class="flex h-screen flex-col font-sans">
  <header class="flex items-center gap-3 border-b border-gray-200 px-5 py-3">
    <h1 class="m-0 text-lg">FSS Architecture Definition Proof-of-Concept</h1>
    <span
      class="rounded-full px-2 py-0.5 text-xs {connectionStatus === 'connected'
        ? 'bg-green-100 text-green-800'
        : 'bg-gray-200 text-gray-800'}"
    >
      {connectionStatus}
    </span>
  </header>
  <div class="flex-1">
    <SvelteFlowProvider>
      <TelemetryFlow bind:connectionStatus />
    </SvelteFlowProvider>
  </div>
</main>
