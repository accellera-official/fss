import { defineConfig, devices } from "@playwright/test";

// FSS Proof-of-Concept — end-to-end smoke test config. Requires the
// same live system backend/smoke-test.ts does — `npm run poc:start` from the repo
// root (zenoh-router plus every participant-*) — so no `webServer` entry here: the
// frontend is pm2-managed alongside the rest of the PoC, this just points at wherever
// it's already listening (see ecosystem.config.cjs).
//
// `workers: 1`: every test below drives the same live backend (one zenoh-router, one set
// of participant processes) rather than an isolated instance per test, so two deploys
// racing each other would just make each other flaky — same reason
// backend/smoke-test.ts is a single sequential script, not a suite run in parallel.
export default defineConfig({
  testDir: "./tests",
  timeout: 30_000,
  workers: 1,
  retries: 0,
  use: {
    baseURL: "http://127.0.0.1:5173",
    trace: "retain-on-failure",
  },
  projects: [{ name: "chromium", use: { ...devices["Desktop Chrome"] } }],
});
