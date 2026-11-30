<script lang="ts">
  // Edge properties dialog, extracted from TelemetryFlow.svelte. Purely presentational:
  // owns its own draft state (editId/editInstance) and the outside-click-to-cancel
  // behavior, but never touches `edges` itself — the parent is the sole owner of that
  // state and decides what Save/Cancel actually mean (including id-uniqueness validation,
  // which needs the full edge list this component doesn't have).
  import type { Edge } from "@xyflow/svelte";
  import type { SimEdgeData } from "./types";
  import type { TransactionData } from "../../../standard/fss/policy/transaction/v1/transaction";
  import { bigintReplacer } from "../wire";

  /** Mirrors TelemetryFlow.svelte's own formatTransactionData() — kept local rather than
   * shared since it's a one-line, purely presentational formatter. */
  function formatTransactionData(data: TransactionData): string {
    if (data instanceof Uint8Array) return `${data.length}B`;
    // bigintReplacer: a nested `bigint` (e.g. Appendix I.2's `tlm-generic-payload.address`,
    // a uint64) throws JSON.stringify outright otherwise — see ../wire.ts's own comment.
    if (typeof data === "object") return JSON.stringify(data, bigintReplacer);
    return String(data);
  }

  let {
    edge,
    position,
    onsave,
    oncancel,
  }: {
    edge: Edge<SimEdgeData>;
    /** Where the dialog's own top-left corner is pinned — the right-click position
     * itself, not a computed/centered layout. */
    position: { x: number; y: number };
    onsave: (result: { id: string; instance: string | null }) => void;
    oncancel: () => void;
  } = $props();

  let editId = $state("");
  let editInstance = $state("");
  // Seeds the draft on mount, and re-seeds it whenever a different edge is opened
  // without this component ever unmounting — e.g. right-clicking a second edge while the
  // dialog is already open.
  $effect(() => {
    editId = edge.id;
    editInstance = edge.data?.instance ?? "";
  });

  // The popover's own DOM node, used only to tell an outside click (which cancels, per
  // handleWindowClick below) apart from a click on the popover's own fields/buttons.
  let popoverEl = $state<HTMLDivElement | undefined>(undefined);

  function save() {
    const id = editId.trim() || edge.id;
    const instance = editInstance.trim() || null;
    onsave({ id, instance });
  }

  /** An outside click cancels the dialog exactly like the Cancel button — no partial
   * commit of whatever was typed. A right-click doesn't fire `click` for the button that
   * opened the dialog, so this never races that open. */
  function handleWindowClick(event: MouseEvent) {
    if (popoverEl && !popoverEl.contains(event.target as Node)) {
      oncancel();
    }
  }

  const flabel = "shrink-0 text-gray-600";
  const finput = "w-40 rounded border border-gray-300 px-2 py-1";
  const btn = "cursor-pointer rounded border border-gray-300 bg-gray-100 px-2.5 py-1.5";
  const btn_dply = "border-green-800 bg-green-800 text-white";
</script>

<div
  class="fixed z-[1000] w-[320px] rounded-lg border border-gray-200 bg-white p-4 font-sans shadow-xl"
  role="dialog"
  aria-labelledby="edge-properties-title"
  style="left: {position.x}px; top: {position.y}px;"
  bind:this={popoverEl}
>
  <h2 id="edge-properties-title" class="m-0 mb-2 text-sm font-semibold">Edge properties</h2>
  <p class="mb-3 text-sm">
    <code>{edge.source}</code>:<code>{edge.sourceHandle}</code>
    &rarr;
    <code>{edge.target}</code>:<code>{edge.targetHandle}</code>
  </p>
  <label class="mb-2.5 flex items-center justify-between gap-3 text-sm">
    <span class={flabel}>Name</span>
    <input class={finput} type="text" bind:value={editId} />
  </label>
  <label class="mb-2.5 flex items-center justify-between gap-3 text-sm">
    <span class={flabel}>Instance</span>
    <input class={finput} type="text" bind:value={editInstance} placeholder="medium_id, blank or 'auto' to auto-resolve" />
  </label>
  <div class="mb-2.5 flex items-center justify-between gap-3 text-sm text-gray-600">
    <span class={flabel}>Assignment</span>
    {#if edge.data?.assignment}
      <span
        >{edge.data.assignment.mediumId ?? "—"} ({edge.data.assignment.resolution}), quantum_sec={edge.data.assignment.quantumSec ??
          "—"}</span
      >
    {:else}
      <em>not yet resolved</em>
    {/if}
  </div>
  <div class="mb-2.5 flex items-center justify-between gap-3 text-sm text-gray-600">
    <span class={flabel}>Last transaction</span>
    {#if edge.data?.transaction}
      <span>{formatTransactionData(edge.data.transaction.data)} ({edge.data.transaction.data_type ?? "?"})</span>
    {:else}
      <em>none observed yet</em>
    {/if}
  </div>
  <div class="flex justify-end gap-2">
    <button class={btn} onclick={oncancel}>Cancel</button>
    <button class="{btn} {btn_dply}" onclick={save}>Save</button>
  </div>
</div>

<svelte:window onclick={handleWindowClick} />
