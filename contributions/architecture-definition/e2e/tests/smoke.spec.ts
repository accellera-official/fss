import { test, expect, type Page } from "@playwright/test";

// FSS Proof-of-Concept — end-to-end smoke test. A browser-driven
// analogue of backend/smoke-test.ts (see its own header comment): same live system
// (`npm run poc:start` from the repo root — zenoh-router plus every participant-*), but
// drives the frontend's own toolbar/canvas instead of publishing `topology`/`control`
// straight to Zenoh, so this also proves the UI itself reflects deploy/run-control/
// transaction state correctly, not just the wire protocol backend/smoke-test.ts already
// covers.
//
// The expected resolution below (n1->cpu0 explicit, n2->bus0 auto, n3->modem0 auto,
// n4->modem1 auto) is design/topology.json + design/capabilities/*.json's current fixed
// content, hardcoded here rather than re-derived the way backend/smoke-test.ts computes
// it dynamically — that resolution algorithm is already proven correct at the protocol
// level there; this test only needs to check the canvas renders whatever the backend
// decided.
const EXPECTED_ASSIGNMENT: Record<string, string> = {
  n1: "cpu0 (explicit)",
  n2: "bus0 (auto)",
  n3: "modem0 (auto)",
  n4: "modem1 (auto)",
};
const NODE_IDS = Object.keys(EXPECTED_ASSIGNMENT);
const EDGE_IDS = ["e1", "e2", "e3"];

/** Assignment (chapter 6) is only shown in NodeDialog.svelte's "Assignment" row (see
 * SimNode.svelte's own comment — the node box itself only ever shows its name/type as
 * plain text, an editable dialog for everything else), not on the node box directly, so
 * checking it means opening the dialog via right-click, asserting, then closing it again
 * (Cancel — never Save, this is read-only) before the caller's next step. */
async function assertAssignment(page: Page, nodeId: string, expectedText: string) {
  const node = page.locator(`[data-id="${nodeId}"]`);
  const box = await node.boundingBox();
  if (!box) throw new Error(`node "${nodeId}" not found on canvas`);
  await page.mouse.click(box.x + box.width / 2, box.y + 20, { button: "right" });
  const dialog = page.getByRole("dialog", { name: "Node properties" });
  await expect(dialog).toContainText(expectedText);
  await dialog.getByRole("button", { name: "Cancel" }).click();
}

// Best-effort: a test that failed partway through shouldn't leave the shared live
// backend mid-run for whichever test (or human) uses it next — mirrors
// backend/smoke-test.ts's own final "stop" stage. Ignored if nothing was ever deployed
// (sendControl() no-ops in TelemetryFlow.svelte without a currentTopologyId).
test.afterEach(async ({ page }) => {
  await page
    .getByRole("button", { name: "Stop" })
    .click({ timeout: 2000 })
    .catch(() => {});
});

test("deploys the design topology, cycles run control, and resolves every node/edge", async ({ page }) => {
  await page.goto("/");
  await expect(page.getByText("connected", { exact: true })).toBeVisible();

  await page.getByRole("button", { name: "Load topology" }).click();
  for (const id of NODE_IDS) await expect(page.locator(`[data-id="${id}"]`)).toBeVisible();
  for (const id of EDGE_IDS) await expect(page.locator(`.svelte-flow__edge[data-id="${id}"]`)).toBeVisible();

  await page.getByRole("button", { name: "Deploy topology" }).click();
  for (const [id, text] of Object.entries(EXPECTED_ASSIGNMENT)) {
    await assertAssignment(page, id, text);
  }
  // No edge should be flagged unresolved (edgeVisualFor()'s dashed red stroke, see
  // TelemetryFlow.svelte) — every edge in design/topology.json resolves cleanly against
  // design/capabilities/*.json's current content.
  for (const id of EDGE_IDS) {
    await expect(page.locator(`.svelte-flow__edge[data-id="${id}"] path`).first()).not.toHaveCSS(
      "stroke",
      "rgb(192, 57, 43)",
    );
  }

  await page.getByRole("button", { name: "Start", exact: true }).click();
  for (const id of NODE_IDS) await expect(page.locator(`[data-id="${id}"]`)).toContainText("running");

  await page.getByRole("button", { name: "Pause" }).click();
  for (const id of NODE_IDS) await expect(page.locator(`[data-id="${id}"]`)).toContainText("paused");

  await page.getByRole("button", { name: "Resume" }).click();
  for (const id of NODE_IDS) await expect(page.locator(`[data-id="${id}"]`)).toContainText("running");

  // design/config.json's showTransactionsOnEdges defaults to false — verified here with
  // the config exactly as shipped (not overridden), complementing the override test below.
  await expect(page.locator(".svelte-flow__edge-label")).toHaveCount(0);

  await page.getByRole("button", { name: "Stop" }).click();
  for (const id of NODE_IDS) await expect(page.locator(`[data-id="${id}"]`)).toContainText("stopped");
});

test("showTransactionsOnEdges renders each edge's last transaction as an inline label", async ({ page }) => {
  // Overrides just this page's own fetch of design/config.json (frontend/src/design.ts's
  // loadKeyConfiguration()) — proves the toggle (KeyConfiguration.showTransactionsOnEdges,
  // TelemetryFlow.svelte's edgeVisualFor()) without touching the real file the other test
  // (and the running PoC) depend on staying at its shipped default.
  await page.route("**/design/config.json", async (route) => {
    const response = await route.fetch();
    const json = await response.json();
    await route.fulfill({ response, json: { ...json, showTransactionsOnEdges: true } });
  });

  await page.goto("/");
  await page.getByRole("button", { name: "Load topology" }).click();
  await page.getByRole("button", { name: "Deploy topology" }).click();
  await page.getByRole("button", { name: "Start", exact: true }).click();

  await expect(page.locator(".svelte-flow__edge-label").first()).toContainText("tx:", { timeout: 15_000 });
});
