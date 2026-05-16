# in-proc-plugin — runnable PoC

Two FSS plugins (cpu + memory) loaded into one process; the
orchestrator wires them up via the bag mechanism + orchestration
vocabulary; cpu issues TLM transactions to mem.

**This example actually builds and runs.**

## Files

```
in-proc-plugin/
├── README.md                    (this file)
├── Makefile
├── include/
│   └── fss_plugin.h             the FSS in-process-plugin C ABI
├── orchestrator.c               root: loads plugins, wires them up
├── cpu_plugin.c                 initiator
└── mem_plugin.c                 target (a 64 KiB memory)
```

## Build & run

```
$ cd examples/in-proc-plugin
$ make run
```

Expected output:

```
[root] loading ./build/cpu_plugin.dylib
[root] loading ./build/mem_plugin.dylib
[root] wiring cpu0.tlm-out → mem0.tlm-in
  [cpu0] connected tlm-out → mem0.tlm-in
[root] lifecycle: initialise
[root] lifecycle: start
  [cpu0] running
  [cpu0] write @0x1000 = 0xa0 → ok
  [cpu0] write @0x1001 = 0xa1 → ok
  [cpu0] write @0x1002 = 0xa2 → ok
  [cpu0] write @0x1003 = 0xa3 → ok
  [cpu0] read  @0x1000       → ok, value=0xa0
  [cpu0] read  @0x1001       → ok, value=0xa1
  [cpu0] read  @0x1002       → ok, value=0xa2
  [cpu0] read  @0x1003       → ok, value=0xa3
[root] lifecycle: stop
[root] lifecycle: finalise
[root] done
```

## What it demonstrates

1. **The standard's bag mechanism is enough** to express orchestration,
   lifecycle, and TLM transactions — no typed bind methods, no per-
   interface vtables, no domain-specific C ABI bolted on top.
2. **One stream-handler signature serves every interaction.**  The
   plugin's only entry point for incoming bags is one function with a
   stream-name argument — `control` for orchestration, `tlm-in` for
   transactions.
3. **The hot path is one indirect call.**  `cpu0`'s TLM write
   becomes `n->peer_handler(n->peer_node, "tlm-in", &req, &resp)` —
   identical cost shape to qbox `fssBusIf::transmit()`.

## Compared to qbox `fss_*`

| Concern                  | qbox                                      | This binding                              |
|--------------------------|-------------------------------------------|-------------------------------------------|
| Plugin entry             | `fssCreateNode(name, configIfHandle)`     | `fss_plugin_create(name, bootstrap_bag)`  |
| Number of typed binders  | 4 (BusIf / EventsIf / TimeSyncIf / ControlIf) | 0 (one stream-handler signature) |
| Channel type             | 6 typed structs                           | 1 (bag)                                   |
| Bus contract             | implicit (item indices 0/1/2/3)            | typed setters/getters (`fss_bag_set_tlm_*`) |
| Per-call overhead (TLM)  | 1 indirect call                           | 1 indirect call + ~10-20 cycles wrapper   |
| Extensibility            | "add an item by name" on `fssBusIf`       | add a field with new qname; receivers ignore unknowns |

## What's hand-rolled vs what would be generated

The four typed-accessor headers (`fss/basics.h`, `fss/tlm-fields.h`,
`fss/orchestration.h`, `fss/discovery.h`) are hand-written for this
PoC.  In a real deployment, `fss-gen-typed-c` would emit them from
the corresponding `interface-examples/*.cddl` files.  The runtime
library `fss-runtime-c/` is hand-written either way — it implements
the bag mechanism itself, which is small enough not to need codegen.

## What's deliberately omitted

- **CBOR encoding.**  In-process uses `encoding="raw"` (the host C
  struct layout, suitable for same-process / same-arch).  Cross-
  process bindings would add a CBOR layer above this runtime.
- **Short-ID negotiation.**  Per-call qname strings; no compression.
  See `design/08-fast-paths-and-encoding.md` for what this would
  cost.
- **Manifest-based discovery.**  The orchestrator hard-codes which
  ports to wire instead of reading peer manifests.  A real
  orchestrator would parse `fss_plugin_manifest()` and decide at
  run time.
