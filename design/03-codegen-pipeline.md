# Codegen pipeline

What tools we need, what already exists, what we have to build.

## Pipeline shape

```
                  ┌──────────────────────────┐
                  │  *.cddl files            │  ← FSS standard cddl/ + user packages
                  └────────────┬─────────────┘
                               │ parsed (RFC 8610 grammar)
                  ┌────────────▼─────────────┐
                  │  CDDL parser (off-shelf) │  ← e.g. cddl-rs, ietf-cddl
                  └────────────┬─────────────┘
                               │ AST
            ┌──────────────────┼──────────────────┐
            │                  │                  │
   fss-gen-typed-c   fss-gen-typed-rs    fss-gen-typed-py
   (typed setters,   (typed setters,    (typed setters,
   typed getters,    typed getters,     typed getters,
   per descriptor)   per descriptor)    per descriptor)
            │                  │                  │
            └──────────────────┼──────────────────┘
                               │ language types + descriptor metadata
            ┌──────────────────▼──────────────────┐
            │  fss-gen-zenoh                      │
            │  - Zenoh keyexpr scaffolding         │
            │  - publish / subscribe / queryable   │
            │  - manifest publication              │
            │  - short-id negotiation              │
            └─────────────────────────────────────┘
                               │
            ┌──────────────────▼──────────────────┐
            │  (later)                            │
            │  fss-gen-fmi                        │
            │  fss-gen-shm                        │
            │  fss-gen-plugin (qbox-style)        │
            └─────────────────────────────────────┘
```

## What's off the shelf

- **CDDL parsing**: [`cddl`](https://crates.io/crates/cddl) is a
  good Rust parser; gives us an AST to walk.  Other languages have
  similar libs but Rust is the natural choice for our codegen tools.
- **CBOR encoding/decoding**: `serde_cbor` (Rust),
  [`tinycbor`](https://github.com/intel/tinycbor) (C),
  `cbor2` (Python).  All sufficient.
- **Zenoh APIs**: `zenoh`, `zenoh-c`, `zenoh-pico` for the C/Rust
  side.

## What FSS-specific tools we have to build

### 1. `fss-gen-typed-<lang>`

For each CDDL descriptor, emit:

- A typed struct in the target language matching the CDDL shape.
- A typed encoder: `(typed-value) → CBOR bytes`.
- A typed decoder: `CBOR bytes → (typed-value)`.
- A typed setter on `fss_bag`:
  `fss_bag_set_<descriptor>(bag, &value)` or equivalent.
- A typed getter on `fss_bag`:
  `fss_bag_get_<descriptor>(bag, &out_value) → bool`.

Per-language; per-descriptor.

### 2. `fss-gen-bag-runtime-<lang>`

The hand-or-generated runtime library implementing:

- `fss_bag` itself (struct, allocators, field iteration)
- `fss_bag_add_raw(bag, qname, version, encoding, bytes, len)`
- `fss_bag_lookup(bag, qname) → option<bytes>`
- `fss_bag_serialise(bag) → CBOR bytes`
- `fss_bag_deserialise(CBOR bytes) → bag`

This is small enough that one hand-written implementation per
language suffices, then `fss-gen-typed-<lang>` produces wrappers
around it.

### 3. `fss-gen-zenoh-<lang>`

For each declared bag-stream (in user manifests, or specified at
codegen time), emit:

- A queryable registration helper.
- A subscriber registration helper.
- A publisher helper.
- A query-issuer helper.
- Manifest publication on session open.
- Short-ID negotiation on first peer contact.

Roughly: 200-500 LOC per language per binding.

### 4. `fss-gen-manifest`

Walks the user's "what streams do I open" declaration and emits a
static manifest bag (as CBOR).  Tiny tool (~100 LOC).

### 5. `fss-gen-conformance-<transport>-<lang>`

Reads the standard's conformance corpus and emits a test harness
for a chosen transport + language.  Needed for the standard's
self-certification process; not for the PoC.

## What lives where

### In `fss-standard/`

- `cddl/fss-bag.cddl`
- (only `cddl/fss-bag.cddl` is in the standard's `cddl/`)
- `spec/`
- `conformance/`
- Nothing executable.

### In `fss-interfaces/`

- Community-curated CDDL packages (`fss-community:tlm-fields`, etc.)
- No code; just CDDL.
- Versioned independently from the standard.

### In `fss-gen/`

- `crates/fss-gen-core/` — CDDL AST walker, shared infrastructure
- `crates/fss-gen-typed-c/`, `-rs/`, `-py/`
- `crates/fss-gen-bag-runtime-c/`, etc.
- `crates/fss-gen-zenoh-c/`, etc.

### In `fss-runtime-c/`, `fss-runtime-rs/`, ...

- The hand-written bag runtime (small).
- Per-transport runtime (Zenoh session management, scouting, etc.).

### In each user node project

- A `fss.toml` (or similar) listing CDDL packages used and bag-streams
  opened.
- `build.rs` / `CMake` / etc. invoking `fss-gen-*` during build.
- Hand-written behaviour code calling generated typed setters/getters.

## User-facing build flow (Zenoh + C)

```
$ ls
my-cpu.fss.toml              ← lists CDDL packages and stream config
my_cpu_main.c                ← my behaviour

$ fss-gen --config my-cpu.fss.toml --target c --transport zenoh --out generated/
# emits:
#   generated/types.h        — typed structs for each known descriptor
#   generated/bag.h, bag.c   — bag runtime (or links against fss-runtime-c)
#   generated/zenoh.h, .c    — zenoh transport glue
#   generated/manifest.cbor  — pre-encoded manifest

$ cc my_cpu_main.c generated/*.c -lzenohc -ltinycbor -o my-cpu
```

## Cost estimate

Building the core MVP for **CDDL → C → Zenoh**:

| Component                          | LOC (Rust) | Time          |
|------------------------------------|------------|---------------|
| CDDL AST walker (`fss-gen-core`)   | 400        | days          |
| `fss-gen-typed-c`                  | 800        | week          |
| `fss-runtime-c` (bag, by hand)     | 600 (C)    | week          |
| `fss-gen-zenoh-c`                  | 600        | week          |
| Conformance harness                | 400        | days          |
| **Total for PoC**                  | ~2.8k LOC  | ~3-4 weeks    |

Per-language adds approximately as much again for the typed-codegen
and runtime-glue pair.
