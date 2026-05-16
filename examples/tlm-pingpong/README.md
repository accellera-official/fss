# tlm-pingpong — worked example

Two FSS nodes — `cpu0` (TLM initiator) and `mem0` (TLM target) — talk
over Zenoh using the FSS bag mechanism + community TLM-fields
descriptors.

This is a **sketch**, not running code.  The point is to show what
each piece of the pipeline produces and where the boundary between
generated and hand-written code falls.

## Files

```
tlm-pingpong/
├── README.md                       (this file)
├── tlm-pingpong.fss.toml           (hand)      what this node uses
├── generated-c/
│   ├── fss_basics.h                (generated) types from fss-community:basics
│   ├── fss_tlm_fields.h            (generated) types from fss-community:tlm-fields
│   ├── fss_axi_extra.h             (generated) types from fss-community:axi-extra
│   └── fss_zenoh_glue.h, .c        (generated) Zenoh transport glue
├── root.c                          (hand)      orchestrator: spawn + wire + lifecycle
├── cpu0_main.c                     (hand)      initiator behaviour
└── mem0_main.c                     (hand)      target behaviour
```

## What this demonstrates

1. **The standard knows nothing about TLM, or anything else.**
   TLM-fields descriptors live in `fss-community:tlm-fields`, basics
   in `fss-community:basics`, both in user-published packages.  The
   standard provides only the bag mechanism — no descriptors at all.

2. **A bag carries multiple fields, including unknown ones.**  The
   initiator adds a vendor-specific `fss-community:axi-extra/cache-attr`
   field; the target may or may not understand it.  Either way, the
   field rides through.

3. **Same schemas, any transport.**  Re-running `fss-gen` against
   the same `tlm-pingpong.fss.toml` with a different transport
   target (e.g. the in-process plugin one) produces a working
   pair without touching the hand-written code.

## Walkthrough

### 1. `tlm-pingpong.fss.toml`

```toml
[node]
name = "cpu0"
version = "0.1.0"

[uses]
packages = [
    "fss-community:basics@0.1.0",              # community
    "fss-community:tlm-fields@0.1.0",          # community
    "fss-community:axi-extra@0.1.0",           # community
    "fss-community:lifecycle@0.1.0",           # community
]

[[stream]]
name = "tlm-out"
purpose = "fss-community:tlm-fields/bus"
direction = "out"

[[stream]]
name = "lifecycle"
purpose = "fss-community:lifecycle/control"
direction = "in"
```

The `mem0` config is identical except `name`, `direction = "in"` for
`tlm-out` (renamed `tlm-in`), etc.

### 2. Generated typed accessors

`fss-gen-typed-c` walks the listed CDDL packages, emits typed
structs and bag setters/getters for each descriptor it finds.  See
`generated-c/`.

### 3. Generated Zenoh glue

`fss-gen-zenoh-c` emits the queryable / subscriber / publish helpers
keyed off the streams declared in `fss.toml`.  Plus a manifest
publisher.  See `generated-c/fss_zenoh_glue.{h,c}`.

### 4. Hand-written behaviour

`cpu0_main.c` constructs a TLM bag using typed setters, optionally
adds a vendor-extra field, and issues a Zenoh query at
`fss/mem0/tlm-in`.

`mem0_main.c` registers a queryable, decodes the bag using typed
getters for the fields it cares about, ignores the rest, and replies
with a response bag.

### 5. Top-down orchestration

`root.c` shows the full bootstrap → wire-up → lifecycle flow:

1. Root publishes a **bootstrap bag** at `fss/<child>/_bootstrap`
   carrying parent + config-source peer-refs.
2. Root **spawns** each child (here, `fork-exec` with the parent's
   Zenoh key passed via env).  The child's first act is to fetch
   its bootstrap bag.
3. Root waits for each child's manifest.
4. Root sends `cpu0` an `fss-community:orchestration/connect-port`
   command saying "wire your tlm-out to mem0's tlm-in".
5. Root drives lifecycle: initialise → start → ... → finalise.

Each child opens a `control` stream on which it accepts orchestration
commands and a `lifecycle` stream on which it accepts phase
transitions.  Both are advertised in its manifest.

### 6. Build

```
fss-gen --config tlm-pingpong.fss.toml --target c --transport zenoh \
        --out generated-c/

cc root.c      generated-c/*.c -lzenohc -ltinycbor -o root
cc cpu0_main.c generated-c/*.c -lzenohc -ltinycbor -o cpu0
cc mem0_main.c generated-c/*.c -lzenohc -ltinycbor -o mem0

./root          # spawns cpu0 and mem0, wires them up, runs simulation
```
