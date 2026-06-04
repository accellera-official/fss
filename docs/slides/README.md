# Slides

Marp markdown deck for explaining FSS.

## Files

- `fss-overview.md` — main deck, ~28 slides covering everything
  from the problem statement through the carrier mechanism, transports,
  orchestration, and open questions.
- `theme.css` — custom Marp theme (`@theme fss`).  Colour palette,
  typography, and a small set of CSS helpers (`.box`, `.layer-stack`,
  `.kpi`) used inline by the deck for diagrams.

## Rendering

[Marp](https://marp.app/) is a markdown-based slide framework.  The
source is plain markdown with front-matter — readable and diffable
as-is.  To render to PDF / HTML / images:

### Via the project's CMake build (recommended)

```
cmake -B build -DFSS_BUILD_SLIDES=ON
cmake --build build --target slides
```

Outputs land in `build/slides/`.

### CLI (one-shot)

```
npm install -g @marp-team/marp-cli
marp --theme-set theme.css fss-overview.md -o fss-overview.html
marp --theme-set theme.css --pdf fss-overview.md -o fss-overview.pdf
```

The `--theme-set` flag is required so the `theme: fss` directive
in the front matter resolves to our `theme.css`.

### VSCode

Install the [Marp for VS Code](https://marketplace.visualstudio.com/items?itemName=marp-team.marp-vscode)
extension and you get live preview + export buttons.  Add this to
your settings.json so the extension finds the theme:

```json
"markdown.marp.themes": ["./slides/theme.css"]
```

### As-is

The markdown is also fine as-is — every slide is a `---`-separated
section.  Read it in any markdown viewer.

## Editing

Each slide is delimited by `---` on its own line.  The very first
`---` block is YAML front matter (theme, pagination, header/footer
settings).  Add or remove slides freely.

## Suggested branches

Possible companion decks for specific audiences:

- `fss-executive.md` — 5-10 slides, no code, for vendor executives
- `fss-implementer.md` — deeper dive on codegen + canonical ABI
- `fss-comparison.md` — head-to-head with FMI / qbox / DDS / WIT
