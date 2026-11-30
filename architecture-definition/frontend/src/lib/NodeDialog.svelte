<script lang="ts">
  // Node properties dialog, mirroring EdgeDialog.svelte's own pattern exactly: purely
  // presentational, owns its own draft state (editId/editNodeType/editInstance) and the
  // outside-click-to-cancel behavior, but never touches `nodes`/`edges` itself — the
  // parent is the sole owner of that state and decides what Save/Cancel actually mean
  // (including id-uniqueness validation and fixing up any edge referencing a renamed
  // node, which needs the full node/edge lists this component doesn't have).
  import type { SimFlowNode } from "./types";

  let {
    node,
    position,
    onsave,
    oncancel,
  }: {
    node: SimFlowNode;
    /** Where the dialog's own top-left corner is pinned — the right-click position
     * itself, not a computed/centered layout. */
    position: { x: number; y: number };
    onsave: (result: { id: string; nodeType: string; instance: string | null }) => void;
    oncancel: () => void;
  } = $props();

  let editId = $state("");
  let editNodeType = $state("");
  let editInstance = $state("");
  // Seeds the draft on mount, and re-seeds it whenever a different node is opened
  // without this component ever unmounting — e.g. right-clicking a second node while the
  // dialog is already open.
  $effect(() => {
    editId = node.id;
    editNodeType = node.data.nodeType;
    editInstance = node.data.instance ?? "";
  });

  // The popover's own DOM node, used only to tell an outside click (which cancels, per
  // handleWindowClick below) apart from a click on the popover's own fields/buttons.
  let popoverEl = $state<HTMLDivElement | undefined>(undefined);

  function save() {
    const id = editId.trim() || node.id;
    const nodeType = editNodeType.trim() || node.data.nodeType;
    const instance = editInstance.trim() || null;
    onsave({ id, nodeType, instance });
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
  aria-labelledby="node-properties-title"
  style="left: {position.x}px; top: {position.y}px;"
  bind:this={popoverEl}
>
  <h2 id="node-properties-title" class="m-0 mb-2 text-sm font-semibold">Node properties</h2>
  <label class="mb-2.5 flex items-center justify-between gap-3 text-sm">
    <span class={flabel}>Name</span>
    <input class={finput} type="text" bind:value={editId} />
  </label>
  <label class="mb-2.5 flex items-center justify-between gap-3 text-sm">
    <span class={flabel}>Type</span>
    <input class={finput} type="text" bind:value={editNodeType} />
  </label>
  <label class="mb-2.5 flex items-center justify-between gap-3 text-sm">
    <span class={flabel}>Instance</span>
    <input
      class={finput}
      type="text"
      bind:value={editInstance}
      placeholder={node.data.assignment?.participantId ?? "participant_id, blank or 'auto' to auto-resolve"}
    />
  </label>
  <div class="mb-2.5 flex items-center justify-between gap-3 text-sm text-gray-600">
    <span class={flabel}>Assignment</span>
    {#if node.data.assignment}
      <span>{node.data.assignment.participantId ?? "—"} ({node.data.assignment.resolution})</span>
    {:else}
      <em>not yet resolved</em>
    {/if}
  </div>
  <div class="flex justify-end gap-2">
    <button class={btn} onclick={oncancel}>Cancel</button>
    <button class="{btn} {btn_dply}" onclick={save}>Save</button>
  </div>
</div>

<svelte:window onclick={handleWindowClick} />
