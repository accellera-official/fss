import { defineConfig, type Plugin, type PluginOption } from 'vite'
import { svelte } from '@sveltejs/vite-plugin-svelte'
import wasm from 'vite-plugin-wasm'
import tailwindcss from '@tailwindcss/vite'
import { createReadStream, existsSync, readdirSync, statSync } from 'node:fs'
import path from 'node:path'

// vite-plugin-wasm's shipped .d.ts doesn't resolve to a callable default export under
// this project's `verbatimModuleSyntax`/`nodenext` settings (a packaging quirk, not a
// runtime issue — confirmed working via the generated dev bundle).
const wasmPlugin = wasm as unknown as () => PluginOption;

// Serves the repo-root design/ directory (design intent: topology.json, per-participant
// capability JSON — see design/README.md) at /design/* in the dev server, so it stays a
// single source of truth instead of being copied into frontend/public/.
const designDir = path.resolve(__dirname, '..', 'design');
function serveDesignDir(): Plugin {
  return {
    name: 'serve-design-dir',
    configureServer(server) {
      server.middlewares.use('/design', (req, res, next) => {
        const file = path.join(designDir, decodeURIComponent(req.url ?? ''));
        if (!file.startsWith(designDir) || !existsSync(file)) return next();
        res.setHeader('Content-Type', 'application/json');
        // Without an explicit Cache-Control, the browser is free to reuse a prior
        // response for an identical fetch() within the same page — editing
        // topology.json/config.json/capabilities/*.json on disk and clicking "Load
        // topology" would then silently keep serving the old content until the page
        // itself reloaded. These files are meant to be hand-edited and picked up live.
        res.setHeader('Cache-Control', 'no-store');
        // A directory (e.g. /design/capabilities/) lists its .json filenames, so the
        // frontend can discover every participant's capability without hardcoding ids.
        if (statSync(file).isDirectory()) {
          res.end(JSON.stringify(readdirSync(file).filter((f) => f.endsWith('.json'))));
          return;
        }
        createReadStream(file).pipe(res);
      });
    },
  };
}

// https://vite.dev/config/
export default defineConfig({
  // @eclipse-zenoh/zenoh-ts ships a wasm-bindgen module (key-expression parsing) using
  // the `import * as wasm from "*.wasm"` ES-module-integration syntax, which esbuild/Vite
  // don't support natively — this plugin adds that support.
  // (vite-plugin-top-level-await is not used: it hard-requires the classic `rollup`
  // package, which Vite 8's rolldown-based build no longer ships.)
  plugins: [wasmPlugin(), tailwindcss(), svelte(), serveDesignDir()],
})
