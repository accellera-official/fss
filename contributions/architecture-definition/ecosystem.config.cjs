// pm2 process definitions for the FSS PoC. Run via `npm run poc:start` (wraps `pm2 start ecosystem.config.cjs`) from the repo root.
const fs = require("node:fs");
const path = require("node:path");

const root = __dirname;
const backendCwd = path.join(root, "backend");
const capabilitiesDir = path.join(root, "design", "capabilities");

// dynamic, capability-driven instance assignment. Each participant advertises a
// fixed `participant_id`, whose full `capability` (participant_type, attributes,
// priority, interfaces — chapter 5) lives in design/capabilities/<id>.json, not here (see
// design/README.md). One pm2 app per capability file found there — add a participant by
// adding a file, not by editing this config. A topology node with an explicit `instance`
// still routes directly to that participant_id (chapter 6.1); a node left
// `instance: null` is auto-resolved against whichever known participant's type matches,
// by priority (chapter 6, 15.3).
const PARTICIPANTS = fs
  .readdirSync(capabilitiesDir)
  .filter((file) => file.endsWith(".json"))
  .map((file) => path.basename(file, ".json"));

module.exports = {
  apps: [
    {
      name: "zenoh-router",
      // Native binary, not a Node script — pm2 needs interpreter: "none" to exec it directly.
      script: "/usr/bin/zenohd",
      args: ["-c", "zenoh/config.json5"],
      interpreter: "none",
      cwd: root,
    },
    ...PARTICIPANTS.map((id) => ({
      name: `participant-${id}`,
      script: "npm",
      args: ["start"],
      interpreter: "none",
      cwd: backendCwd,
      env: { FSS_PARTICIPANT_ID: id },
    })),
    {
      name: "frontend",
      script: "npm",
      args: ["run", "dev", "--", "--host", "127.0.0.1", "--port", "5173"],
      interpreter: "none",
      cwd: path.join(root, "frontend"),
    },
  ],
};
