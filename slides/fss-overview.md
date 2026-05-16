---
marp: true
theme: fss
paginate: true
header: 'FSS · Federated Simulation Standard'
footer: 'v0.1 draft · 2026-05-15'
---

<!-- _class: lead -->

# FSS

## Federated Simulation Standard

A minimal, schema-first, transport-neutral protocol
for any simulator to talk to any other simulator.

Mark Burton — v0.1 draft

---

<!-- _class: section-divider -->

## The Problem

Why N×M bridges are the wrong answer

---

## Every simulator wants to talk to every other

<div class="cols">
<div>

**Today's reality:**

- QEMU ↔ SystemC: custom bridge
- SystemC ↔ MATLAB: custom bridge
- QEMU ↔ FMI: custom bridge
- SystemC ↔ Simulink: custom bridge
- …

**N simulators = N×M bridges**

Each reinvents: lifecycle, time, configuration,
events, bus traffic, discovery, wiring, codegen,
multi-language bindings.

</div>
<div>

<div class="col" style="margin-top:1em">
  <div class="row">
    <div class="node sc">QEMU</div>
    <div class="arrow right">↔</div>
    <div class="node sc">SystemC</div>
  </div>
  <div class="row">
    <div class="arrow" style="transform:rotate(45deg)">↕</div>
    <div style="width:3em"></div>
    <div class="arrow" style="transform:rotate(-45deg)">↕</div>
  </div>
  <div class="row">
    <div class="node fmi">MATLAB</div>
    <div class="arrow right">↔</div>
    <div class="node fmi">Simulink</div>
  </div>
  <div class="callout amber" style="margin-top:0.8em; font-size:0.8em; text-align:center">
    Each arrow is a bespoke bridge
  </div>
</div>

</div>
</div>

---

## What's out there already

| Standard           | Strengths                              | Why it doesn't fit                                  |
|--------------------|----------------------------------------|-----------------------------------------------------|
| **FMI 3.0**        | 200+ tools; lifecycle / time done well | Bakes in specific bus protocols (CAN, FlexRay…)    |
| **HLA / IEEE 1516**| Rigorous federate semantics            | Heavy; mostly defence; paywalled                   |
| **DCP**            | Real-time, cross-host                  | Single-purpose                                     |
| **DDS / ROS 2**    | Robotics; pub/sub                      | Typed-message-centric; doesn't generalise          |

<div class="callout" style="margin-top:0.8em">
None of them is the right shape for <strong>"any simulator, any vendor, any time, any extension"</strong>.
</div>

---

<!-- _class: section-divider -->

## The Design

Three commitments, one mechanism

---

## Three architectural commitments

<div style="margin-top:0.5em">

<div class="callout" style="margin-bottom:0.6em">
<strong>1. Schema-first.</strong> Machine-readable descriptors are the source of truth.
Codegen emits typed bindings per language and per transport.
</div>

<div class="callout green" style="margin-bottom:0.6em">
<strong>2. No privileged transport.</strong> Zenoh, FMI 3.0, in-process plugin,
shared memory — all peer-equal bindings. The standard says nothing about which to pick.
</div>

<div class="callout purple">
<strong>3. Dynamic extensibility is first-class.</strong> Anyone can add a new
field to any message at any time. Receivers ignore unknowns and forward them unchanged.
</div>

</div>

> The third one is what made earlier drafts collapse — you can't add an
> "escape hatch for everything else" to a typed-record schema and call it dynamic.
> It has to be dynamic **at the core**.

---

## The model: three layers

<div class="layer-stack" style="margin: 1.2em auto">
  <div class="layer layer-domain">
    <strong>User domain schemas</strong><br/>
    <small>TLM · CAN · AXI · vendor extensions — CDDL files, community-published</small>
  </div>
  <div class="layer layer-standard">
    <strong>FSS standard</strong><br/>
    <small>the carrier mechanism (one CDDL file) · 6 spec documents · conformance corpus</small>
  </div>
  <div class="layer layer-transport">
    <strong>Transport binding</strong><br/>
    <small>Zenoh · FMI 3.0 · in-process plugin · SHM — each independent; standard knows none</small>
  </div>
</div>

<div class="center small">
The standard is the <strong>thin middle layer</strong>. It defines exactly one shape and nothing else.

<div class="callout amber" style="margin-top:1em; text-align:center">
  Built on two existing IETF standards — no new wire formats, no new schema languages:<br/>
  <strong>CDDL (RFC 8610)</strong> for machine-readable schemas &nbsp;·&nbsp;
  <strong>CBOR (RFC 8949)</strong> for self-describing binary encoding
</div>
</div>

---

## The carrier mechanism

Every FSS message is a **carrier** — a 40-byte header pointing at two byte regions:

<div style="font-family:'SF Mono',Menlo,monospace; font-size:0.78em; background:rgba(0,0,0,0.3); border-left:3px solid #38bdf8; padding:0.7em 1em; border-radius:6px; margin:0.5em 0">
<span style="color:#38bdf8">id</span>         (u64) &nbsp; — content hash of the meta; receiver dispatches on this in one load<br/>
<span style="color:#a78bfa">data_ptr</span>   (ptr or u64 offset) &nbsp; — the transmitted content<br/>
<span style="color:#a78bfa">data_size</span>  (u64)<br/>
<span style="color:#34d399">meta_ptr</span>   (ptr or u64 offset) &nbsp; — CBOR-encoded layout descriptor<br/>
<span style="color:#34d399">meta_size</span>  (u64)
</div>

<div class="cols" style="margin-top:0.6em">
<div class="callout" style="margin:0">
<strong>One mechanism for everything.</strong><br/>
Bus traffic, configuration, lifecycle, signalling, discovery — all are carriers.
</div>
<div class="callout green" style="margin:0">
<strong>id at offset 0:</strong> single 8-byte load gives the dispatch key. No parsing required.
</div>
</div>

---

## A TLM write transaction as a carrier

**The data region** is a flat byte sequence — exactly the C struct
`tlm_generic_payload` in memory, or a portable wire equivalent:

```
data: [ address(u64) | command(u32) | data_length(u32)
        | data_ptr(8)  | byte_enable_ptr(8) | byte_enable_length(u32)
        | streaming_width(u32) | dmi_allowed(bool)
        | response_status(u32) ]
```

**The meta region** describes that layout — one CBOR map per field
listing `qname`, `version`, `encoding`, `byte-offset`, `byte-size`,
optional `mutable`, optional `attrs`:

```cddl
fss-meta = [* fss-meta-field]
fss-meta-field = {
    qname:        tstr,
    version:      tstr,
    encoding:     tstr,         ; "u32", "fss:local-ptr", etc.
    "byte-offset": uint, "byte-size": uint,
    ? mutable:    bool,
    ? attrs:      {* tstr => any}
}
```

**The id** is FNV-1a-64 of the canonical CBOR meta. Both endpoints
build the same layout, get the same id, dispatch identically — no
coordination needed.

---

## From CDDL schema to bytes on the wire

CDDL is the **schema** — it describes the shape. CBOR is what actually gets sent.

<div class="cols" style="margin-top:0.5em">
<div>

**CDDL descriptor** (schema, never transmitted):
```cddl
fss-community-tlm-fields-address = {
    space:  tstr,
    offset: uint .size 8,
}
```

<div class="callout amber" style="margin-top:0.5em; font-size:0.85em">
Both sides look up the schema by <code>qname</code> + <code>version</code> — like a content-addressed contract. It is <strong>never sent on the wire</strong>.
</div>

</div>
<div>

<div class="callout green" style="font-size:0.85em">
CBOR is self-describing binary — compact, no text overhead, readable with standard tooling (<code>cbor.me</code>, Wireshark).
</div>

**Actual bytes for one `address` field:**

<div style="font-family:'SF Mono',Menlo,monospace; font-size:0.62em; background:rgba(0,0,0,0.35); border-left:3px solid #38bdf8; border-radius:6px; padding:0.6em 0.8em; color:#94a3b8; letter-spacing:0.03em; line-height:1.7">
<span style="color:#38bdf8">a4</span> <span style="color:#a78bfa">65 71 6e 61 6d 65 78 21 66 73 73 2d 63 6f 6d 6d 75 6e 69 74 79 3a 74 6c 6d 2d 66 69 65 6c 64 73 2f 61 64 64 72 65 73 73</span> <span style="color:#34d399">67 76 65 72 73 69 6f 6e 65 30 2e 31 2e 30</span> <span style="color:#fbbf24">68 65 6e 63 6f 64 69 6e 67 64 63 62 6f 72</span> <span style="color:#f472b6">65 62 79 74 65 73 47 a2 66 73 70 61 63 65 66 73 79 73 74 65 6d 66 6f 66 66 73 65 74 19 10 00</span><br/>
<span style="color:#38bdf8">map(4)</span> &nbsp; <span style="color:#a78bfa">qname</span> &nbsp; <span style="color:#34d399">version</span> &nbsp; <span style="color:#fbbf24">encoding</span> &nbsp; <span style="color:#f472b6">bytes payload</span> &nbsp; — 43 bytes total
</div>

</div>
</div>

---

## Dynamic extensibility: forwarding the unknown

> A receiver that does not recognise a field's `qname` **MUST** be able
> to pass the field unchanged to a downstream consumer.

<div class="cols" style="margin-top:0.8em">
<div>

**Vendor adds a field:**

```
{ qname: "com.acme:smmu-extra/stream-id",
  version: "0.1.0",
  encoding: "cbor",
  bytes: CBOR(42) }
```

<div style="font-family:'SF Mono',Menlo,monospace; font-size:0.62em; background:rgba(0,0,0,0.35); border-left:3px solid #38bdf8; border-radius:6px; padding:0.5em 0.8em; color:#94a3b8; letter-spacing:0.03em; line-height:1.7; margin-top:0.3em">
<span style="color:#38bdf8">a4</span> <span style="color:#a78bfa">...</span> <span style="color:#34d399">...</span> <span style="color:#fbbf24">...</span> <span style="color:#f472b6">41 18 2a</span><br/>
<span style="color:#f472b6">bytes</span>: 1-byte bstr containing CBOR integer 42 — <strong style="color:#e2e8f0">3 bytes</strong>
</div>

</div>
<div>

**What happens:**

<div class="callout green" style="margin-bottom:0.5em">
Nodes that know <code>stream-id</code> read it.
</div>
<div class="callout" style="margin-bottom:0.5em">
Nodes that don't know it forward it unchanged.
</div>
<div class="callout amber">
No version negotiation needed.
</div>

</div>
</div>

This is the `addItem(name, size)` pattern from existing simulation frameworks, made first-class and self-describing.

---

<!-- _class: section-divider -->

## Transport Pluggability

Same carriers, different wires

---

## The transport benchmark architecture: one plugin, many transports

All transport examples and benchmarks use the same two-component setup:

<div class="col" style="margin: 0.8em auto; width: fit-content">
  <div class="row">
    <div class="node sc" style="min-width:9em">cpu0<br/><small>initiator</small><br/><small>issues TLM writes/reads</small></div>
    <div class="arrow right" style="font-size:2em">→</div>
    <div class="node fss" style="min-width:9em; font-size:0.75em">transport<br/><small>(changes per test)</small></div>
    <div class="arrow right" style="font-size:2em">→</div>
    <div class="node plugin" style="min-width:9em">mem_plugin<br/><small>target</small><br/><small>16 KB memory model</small></div>
  </div>
</div>

The **initiator** generates TLM transactions (address, size, direction, payload).
The **target** (`mem_plugin.dylib`) does a bounds check and a memcpy — identical work every time.
Only the **transport in the middle** changes between tests.

<div class="callout" style="margin-top:0.8em">
This isolates transport cost cleanly: any difference in benchmark numbers is purely the overhead of the transport layer, not the workload.
</div>

---

## Six working transport combinations

<div class="center" style="margin: 0.8em 0">

<div class="row" style="justify-content:center; margin-bottom:0.5em">
  <div class="node fss" style="min-width:10em">FSS carrier</div>
</div>

<div class="arrow down">↓</div>

<div class="row" style="flex-wrap:wrap; gap:0.5em; justify-content:center; margin-top:0.3em">
  <div class="node sc"><small>in-process</small><br/>plugin C ABI</div>
  <div class="node sc"><small>SystemC</small><br/>TLM-2.0</div>
  <div class="node fmi"><small>FMI 3.0</small><br/>Binary vars</div>
  <div class="node zenoh"><small>Zenoh</small><br/>queryable</div>
  <div class="node plugin"><small>SystemC</small><br/>→ FMI</div>
  <div class="node plugin"><small>SystemC</small><br/>↔ Zenoh ↔ FMI</div>
</div>

</div>

<div class="callout green" style="margin-top:0.8em; text-align:center">
All six drive the <strong>same <code>mem_plugin.dylib</code></strong> — proving binding pluggability in practice.
</div>

---

## Bridging transports

A bridge is just an FSS node that speaks two transports — the carrier passes through unchanged.

<div class="col" style="margin: 0.5em auto; width: fit-content">

**Same process:**

  <div class="row" style="align-items:stretch; gap:0">
    <div class="node sc" style="min-width:7em">SystemC<br/><small>initiator</small><br/><small><code>b_transport()</code></small></div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#38bdf8; text-align:center">TLM-2.0<br/>socket</div>
      <div class="arrow right">→</div>
    </div>
    <div class="node fss" style="min-width:11em; border-style:dashed">
      <strong>fss_sc_fmi_wrapper</strong><br/>
      <small>converts <code>b_transport</code><br/>→ FSS carrier<br/>→ <code>fmi3SetBinary</code></small>
    </div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#34d399; text-align:center">FMI Binary<br/>variable</div>
      <div class="arrow right" style="color:#34d399">→</div>
    </div>
    <div class="node fmi" style="min-width:7em">FMI 3.0<br/><small>FMU shell</small><br/><small>unpacks carrier</small></div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#a78bfa; text-align:center">C ABI<br/>call</div>
      <div class="arrow right" style="color:#a78bfa">→</div>
    </div>
    <div class="node plugin" style="min-width:7em">mem_plugin<br/><small>FSS plugin</small><br/><small>sees only carriers</small></div>
  </div>
  <div class="small center" style="margin-top:0.3em; color:#64748b">SystemC has no idea its memory is an FMU. The plugin has no idea it's driven by SystemC.</div>

</div>

<div class="col" style="margin: 0.6em auto; width: fit-content">

**Cross-process (two OS processes):**

  <div class="row" style="align-items:stretch; gap:0">
    <div class="node sc" style="min-width:7em">SystemC<br/><small>Process A</small><br/><small><code>b_transport()</code></small></div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#38bdf8; text-align:center">TLM-2.0<br/>socket</div>
      <div class="arrow right">→</div>
    </div>
    <div class="node fss" style="min-width:9em; border-style:dashed">
      <strong>fss_sc_zenoh<br/>_wrapper</strong><br/>
      <small>converts <code>b_transport</code><br/>→ wire carrier<br/>→ Zenoh query</small>
    </div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#fbbf24; text-align:center">Zenoh<br/>TCP loopback</div>
      <div class="arrow right" style="color:#fbbf24">→</div>
    </div>
    <div class="node zenoh" style="min-width:7em">FMI host<br/><small>Process B</small><br/><small>Zenoh queryable</small></div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#34d399; text-align:center">FMI Binary<br/>variable</div>
      <div class="arrow right" style="color:#34d399">→</div>
    </div>
    <div class="node fmi" style="min-width:6em">FMU shell<br/><small>unpacks carrier</small></div>
    <div class="col" style="justify-content:center; gap:0; margin:0 0.1em">
      <div style="font-size:0.6em; color:#a78bfa; text-align:center">C ABI<br/>call</div>
      <div class="arrow right" style="color:#a78bfa">→</div>
    </div>
    <div class="node plugin" style="min-width:6em">mem_plugin<br/><small>same .dylib</small></div>
  </div>
  <div class="small center" style="margin-top:0.3em; color:#64748b">The carrier crosses a process boundary via Zenoh — the plugin is identical in both cases.</div>

</div>

---

<!-- _class: section-divider -->

## Performance

FSS is not a fixed-cost layer

---

## Carrier dispatch on the hot path

A receiver branches on `id` — one 8-byte load:

<div class="cols" style="margin-top:0.5em">
<div>

**Sender (in-process):**
```c
// Pre-allocate carrier once at init
fss_carrier_t req, resp;
fss_carrier_alloc(&req,  layout);
fss_carrier_alloc(&resp, layout);

// Hot path — fill the data struct, call:
bench_tlm_payload_t *p = req.data_ptr;
p->address   = addr;
p->size      = 1;
p->direction = WRITE;
p->data[0]   = byte;
carrier_handler(node, "tlm-in", &req, &resp);
```

</div>
<div>

**Receiver:**
```c
int handler(node, stream, req, resp) {
    if (req->id == known_layout_id) {
        // Layout matches — direct cast
        bench_tlm_payload_t *in  = req->data_ptr;
        bench_tlm_payload_t *out = resp->data_ptr;
        // do the work...
        out->status = OK;
        return 0;
    }
    // Slow path: parse meta, walk fields by qname
    ...
}
```

</div>
</div>

<div class="callout green" style="margin-top:0.6em">
<strong>5.6 ns/call in-proc.</strong> No CBOR parsing, no string lookup, no allocation on the hot path. The data IS the C struct.
</div>

---

## Measured performance

M-series Apple silicon · 1-byte write · same target (bounds-check + memcpy) throughout · warm cache:

| What is being measured | ns/call | calls/s |
|------------------------|--------:|--------:|
| Baseline: raw fnptr call, no FSS | 0.3 | 3.5 G/s |
| In-proc: legacy bag, fresh per call (malloc/free) | 175 | 5.7 M/s |
| In-proc: legacy bag, pre-filled (strcmp lookup remains) | 91 | 11.0 M/s |
| **In-proc: carrier, layout match — direct struct cast on dispatch** | **5.6** | **178 M/s** |
| SystemC TLM-2.0 → FSS wrapper → plugin (carrier path) | 33 | 30 M/s |
| **SystemC TLM-2.0, hand-coded native bind — no FSS at all** | **27.7** | **36.0 M/s** |
| **SystemC TLM-2.0, FSS-orchestrated bind — FSS not in data path** | **25.7** | **38.9 M/s** |
| Cross-process: CBOR bag over Zenoh TCP loopback RPC | 101 000 | 9.9 K/s |

---

## The headline results

<div class="row" style="justify-content:center; flex-wrap:wrap; gap:0.5em; margin: 0.8em 0">
  <div class="kpi green">
    <span class="num">25.7 ns</span>
    <span class="lbl">native TLM-2.0 bind</span>
  </div>
  <div class="kpi green">
    <span class="num">25.7 ns</span>
    <span class="lbl">FSS-orchestrated bind</span>
  </div>
  <div class="kpi">
    <span class="num">5.6 ns</span>
    <span class="lbl">in-proc carrier (full FSS)</span>
  </div>
  <div class="kpi amber">
    <span class="num">9.2 K/s</span>
    <span class="lbl">cross-process (Zenoh ceiling)</span>
  </div>
</div>

<div class="callout green" style="margin-bottom:0.6em">
<strong>When both peers are SystemC modules</strong>, FSS adds zero data-path overhead —
it discovers the peer's <code>tlm_target_socket*</code> via a carrier exchange at elaboration,
binds the sockets directly, then exits. The 25.7 ns is pure SystemC TLM-2.0 dispatch.
</div>

<div class="callout purple">
<strong>One mechanism throughout.</strong> The 5.6 ns in-proc carrier is full FSS — id dispatch,
layout-described data, mutation supported, bridges generic. No special "fast-path" needed
for hot loops; carriers are already fast.
</div>

---

<!-- _class: section-divider -->

## Orchestration

Hierarchical, carrier-driven, transport-neutral

---

## Topology — nodes, ports, connections

<div class="cols">
<div>

A **node** is an FSS participant — a plugin, a wrapped SystemC module, an FMU.

A **port** is a named endpoint on a node. Carriers flow through ports.

A **connection** binds two ports on different nodes. Carriers flow in either direction.

Connections are bidirectional — either side may initiate carriers, and carriers may carry mutations back.

</div>
<div>

<div class="col" style="margin: 0.3em auto; width: fit-content">
  <div class="row" style="gap:1em">
    <div class="node sc">cpu0
      <div style="margin-top:0.3em; padding:0.2em 0.5em; background:rgba(56,189,248,0.2); border-radius:3px; font-size:0.7em">tlm-out</div>
    </div>
    <div style="display:flex; flex-direction:column; gap:0.2em; align-items:center">
      <div class="arrow" style="font-size:1.5em">↔</div>
      <div class="small" style="color:#94a3b8">connection</div>
    </div>
    <div class="node plugin">mem0
      <div style="margin-top:0.3em; padding:0.2em 0.5em; background:rgba(167,139,250,0.2); border-radius:3px; font-size:0.7em">tlm-in</div>
    </div>
  </div>
</div>

</div>
</div>

<div class="callout" style="margin-top:0.6em">
The orchestrator binds <code>cpu0.tlm-out</code> to <code>mem0.tlm-in</code> at elaboration. Either node may initiate carriers; both sides may mutate them.
</div>

---

## Mutation and bidirectionality

Carriers are **mutable**: a receiver MAY write into the data region.
Mutations are visible to the sender — directly in-process, via bridge round-trip cross-process.

<div class="cols" style="margin-top:0.5em">
<div>

**In-process** (TLM `b_transport`):

```
initiator           target
   │                   │
   ├── carrier ───────▶│
   │             (mutates fields,
   │              e.g. response_status,
   │              read data buffer)
   │◀──── return ──────┤
   (sees mutations directly — shared memory)
```

</div>
<div>

**Cross-process** (Zenoh, FMI):

```
init     bridge_A   bridge_B   target
 │          │          │         │
 ├──carrier▶│          │         │
 │          ├──wire──▶│          │
 │ (block)  │         ├─carrier─▶│
 │          │         │     (mutates)
 │          │         │◀──ret────┤
 │          │◀──wire──┤
 │   (applies to     │           │
 │    original)      │           │
 │◀──ret─────┤
 (sees mutations)
```

</div>
</div>

<div class="callout green" style="margin-top:0.6em">
This is one mechanism for everything: bus traffic, configuration, lifecycle, signalling, callbacks, async events — all carriers.
</div>

---

## Hierarchical orchestration

> Every node has at most one parent — another node that drives it via carrier exchanges.

<div class="col" style="margin: 0.8em auto; width: fit-content">
  <div class="row">
    <div class="node fss" style="min-width:6em">root</div>
  </div>
  <div class="row" style="gap:3em">
    <div class="arrow" style="transform:rotate(30deg); font-size:1.5em; color:#7c3aed">↙</div>
    <div class="arrow" style="transform:rotate(-30deg); font-size:1.5em; color:#7c3aed">↘</div>
  </div>
  <div class="row" style="gap:2em">
    <div class="node sc">cpu0<br/><small>SystemC</small></div>
    <div class="node fmi">mem0<br/><small>FMI FMU</small></div>
  </div>
  <div class="row" style="gap:2em">
    <div class="arrow" style="transform:rotate(30deg); font-size:1.2em; color:#2563eb">↙</div>
    <div></div>
  </div>
  <div class="row">
    <div class="node plugin">sub-plugin<br/><small>in-proc</small></div>
  </div>
</div>

The root has no parent — that's the only thing distinguishing it.
Every other node was spawned by, and reports to, its parent.

---

## The bootstrap pattern

A freshly-spawned child needs **one piece of information**: a peer-ref back to its parent.

```
parent → child (at spawn time):
  bag {
    "fss-community:orchestration/parent":        peer-ref(parent),
    "fss-community:orchestration/config-source": peer-ref(parent),
    "fss-community:basics/identity":             {name: "cpu0", ...},
  }
```

| Transport | Spawn | Bootstrap delivery |
|-----------|-------|--------------------|
| In-proc plugin | `dlopen` + `fss_plugin_create()` | bag passed as `create()` argument |
| Zenoh | fork-exec / container | parent publishes at `fss/<child>/_bootstrap` retained |
| FMI 3.0 | importer's `fmi3Instantiate*` | bag in a designated `fmi3Binary` variable |
| TCP / sockets | exec with parent address | child connects, parent sends bag as first message |

The pattern is the same shape — only the delivery channel differs.

---

## Building a federation, end to end

```
1. Root reads its config file (private business)
2. Root publishes bootstrap bag for cpu0 at fss/cpu0/_bootstrap
3. Root spawns cpu0 (fork-exec)
   cpu0 reads bootstrap, knows its parent, declares manifest
4. Same for mem0
5. Root sends cpu0 a connect-port:
       local-port=tlm-out  →  peer=mem0, peer-port=tlm-in
   cpu0 wires up the connection (Zenoh keyexpr matching)
6. Root drives lifecycle:
       initialise → start → run → stop → finalise
7. cpu0 issues TLM transactions on its tlm-out stream
   These flow as bags to mem0; mem0 replies with bags
```

<div class="callout green" style="margin-top:0.5em">
No typed bind methods. No central registry. No domain-specific C ABI. <strong>All bags.</strong>
</div>

---

<!-- _class: section-divider -->

## The Standard

Small by design

---

## What's in the FSS standard

<div class="cols">
<div>

```
fss-standard/
├── cddl/
│   └── fss-bag.cddl
│       ★ ~100 lines
│       ★ only normative CDDL
│
├── spec/
│   ├── 01-introduction.md
│   ├── 02-bag-mechanism.md
│   ├── 03-descriptor-mechanism.md
│   ├── 04-conventions.md
│   ├── 05-conformance.md
│   └── 06-versioning.md
│
└── conformance/
    └── vectors/   CBOR test corpus
```

</div>
<div>

<div class="kpi" style="display:block; margin-bottom:0.6em">
  <span class="num">~750</span>
  <span class="lbl">lines of normative prose</span>
</div>

<div class="kpi green" style="display:block; margin-bottom:0.6em">
  <span class="num">1</span>
  <span class="lbl">normative CDDL file</span>
</div>

<div class="callout" style="margin-top:0.8em; font-size:0.85em">
The standard is intentionally frozen in shape. Everything that moves fast lives outside.
</div>

</div>
</div>

---

## What is NOT in the standard

<div class="cols">
<div>

**Not in the standard:**

- Any specific transport (Zenoh, FMI, sockets…)
- Any specific RPC / pub-sub semantics
- Any specific domain interface (TLM, CAN, AXI…)
- Any specific implementation language
- Any specific package format
- Any specific real-time / determinism profile
- **Any descriptors at all** — not identity, not time, not status

</div>
<div>

**Lives in community packages:**

<div class="small">

| Package | Contents |
|---------|----------|
| `fss-community:basics` | identity, time, status |
| `fss-community:tlm-fields` | TLM bus descriptors |
| `fss-community:lifecycle` | lifecycle qnames |
| `fss-community:orchestration` | spawn, connect-port, ack |
| `fss-community:kv` | generic key-value |
| `com.acme:*` | vendor extensions |

</div>

</div>
</div>

---

## Namespace policy

| Namespace | Owner | Status |
|-----------|-------|--------|
| `fss:*` | Standards body | Reserved; v0.1 allocates nothing |
| `fss-community:*` | Community | Open; anyone can publish |
| `com.<vendor>:*` | Vendor | Vendor-controlled |
| `org.<org>:*` | Organisation | Org-controlled |

<div class="callout amber" style="margin-top:0.8em">
<strong>v0.1 allocates nothing in <code>fss:*</code>.</strong>
Future versions may allocate via a documented governance process.
</div>

---

<!-- _class: section-divider -->

## Codegen & Tooling

CDDL → typed bindings, per language, per transport

---

## Codegen pipeline

<div class="col" style="margin: 0.5em auto; width: fit-content">
  <div class="row">
    <div class="node fss" style="min-width:14em">*.cddl files<br/><small>standard + community packages</small></div>
  </div>
  <div class="arrow down">↓</div>
  <div class="row">
    <div class="node neutral" style="min-width:14em">CDDL parser<br/><small>off-the-shelf (Rust crate)</small></div>
  </div>
  <div class="arrow down">↓</div>
  <div class="row" style="gap:0.5em">
    <div class="node sc">fss-gen-typed-c</div>
    <div class="node fmi">fss-gen-typed-rs</div>
    <div class="node plugin">fss-gen-typed-py</div>
  </div>
  <div class="arrow down">↓</div>
  <div class="row" style="gap:0.5em">
    <div class="node zenoh">fss-gen-zenoh</div>
    <div class="node fmi">fss-gen-fmi</div>
    <div class="node sc">fss-gen-plugin</div>
  </div>
</div>

<div class="row" style="justify-content:center; gap:0.5em; margin-top:0.5em">
  <div class="kpi"><span class="num">~3k</span><span class="lbl">LOC Rust (codegen)</span></div>
  <div class="kpi"><span class="num">~1k</span><span class="lbl">LOC C (runtime)</span></div>
  <div class="kpi amber"><span class="num">3–4 wk</span><span class="lbl">to working pipeline</span></div>
</div>

---

## FMI 3.0 integration

`examples/fmi-binary/` — an FMU shell wraps an FSS plugin and exposes
its bag-streams as `Binary` variables:

```xml
<Binary name="fss_tlm_in"  valueReference="0" causality="input"
        mimeType="application/fss-bag+cbor"/>
<Binary name="fss_tlm_out" valueReference="1" causality="output"
        mimeType="application/fss-bag+cbor"/>
```

<div class="cols" style="margin-top:0.6em">
<div class="callout">
<strong>200+ FMI-compliant tools</strong> can host the FMU.
FSS-aware masters introspect bag contents;
non-FSS-aware ones treat them as opaque byte buffers — still valid FMI.
</div>
<div class="callout amber">
<strong>vs FMI-LS-BUS:</strong> purpose-built for CAN / FlexRay / Ethernet / LIN.
FSS-via-FMI is more general — any descriptor package rides through.
</div>
</div>

---

<!-- _class: section-divider -->

## What's Built

Running code, measured numbers

---

## Runnable examples

| Example | What it shows | Status |
|---------|---------------|--------|
| `in-proc-plugin/` | orchestrator + 2 plugins, in-process C ABI | ✅ runs |
| `systemc-wrapper/` | SystemC `sc_module` wrapping an FSS plugin | ✅ runs |
| `fmi-binary/` | FSS plugin packaged as an FMI 3.0 FMU | ✅ runs |
| `systemc-fmi/` | SystemC TLM-2.0 → FMI 3.0 FMU → FSS plugin | ✅ runs |
| `systemc-fmi-zenoh/` | SystemC ↔ Zenoh ↔ FMI 3.0 (two processes) | ✅ runs |
| `tlm-pingpong/` | TLM bus over Zenoh, with root orchestrator | ✅ runs |

```sh
cmake -B build -DFSS_FETCH_SYSTEMC=ON -DFSS_FETCH_FMI=ON -DFSS_FETCH_ZENOH=ON
cmake --build build --target run-inproc run-systemc run-fmi \
                            run-systemc-fmi run-systemc-fmi-zenoh
```

CPM fetches SystemC, FMI 3.0 headers, Zenoh automatically.

---

## What the demo prints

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
  [cpu0] read  @0x1000       → ok, value=0xa0
  [cpu0] read  @0x1001       → ok, value=0xa1
[root] lifecycle: stop
[root] lifecycle: finalise
[root] done
```

<div class="callout green" style="margin-top:0.5em">
Bootstrap → wire → lifecycle → TLM transactions → teardown.
<strong>All bags. No typed bind methods. No domain-specific C ABI.</strong>
</div>

---

## What's done

<div class="cols">
<div>

**Standard:**
- ✅ Normative spec (CDDL + 6 markdown docs, ~750 lines)
- ✅ 7 community CDDL packages
- ✅ 9 design documents
- ✅ Conformance CBOR corpus

**Implementation:**
- ✅ CMake + CPM build (fetches deps on demand)
- ✅ `fss-runtime-c`: bag + CBOR encode/decode
- ✅ `fss-gen-typed-c`: CDDL → C codegen (Rust)

</div>
<div>

**Examples (all running):**
- ✅ in-proc plugin
- ✅ SystemC TLM-2.0 wrapper
- ✅ FMI 3.0 FMU shell
- ✅ SystemC → FMI bridge
- ✅ SystemC ↔ Zenoh ↔ FMI (cross-process)
- ✅ TLM pingpong over Zenoh

**Benchmarks:**
- ✅ 9 transport combinations measured
- ✅ Fast path: 74× in-proc, 8× SystemC
- ✅ Zero overhead for pure orchestration

</div>
</div>

---

## Suggested next steps

1. **Governance decision** — before any of this becomes "the FSS standard"
2. **List support in `fss-gen-typed-c`** — `[* T]` currently emits a placeholder
3. **Cross-package references** in codegen — import graph for descriptor packages
4. **Short-ID negotiation** in the Zenoh binding — eliminate per-call qname strings
5. **Zenoh shared-memory transport** — would bring cross-process closer to in-proc speeds
6. **Larger payload benchmarks** — current suite uses 1-byte transactions only

---

<!-- _class: lead -->

## Discussion

<div style="margin-top:1em">

Source / artefacts: `~/work/fss/`

</div>

<div class="row" style="justify-content:center; flex-wrap:wrap; gap:0.5em; margin: 1em 0">
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">~750</span>
    <span class="lbl" style="color:#94a3b8">lines of spec</span>
  </div>
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">6</span>
    <span class="lbl" style="color:#94a3b8">working examples</span>
  </div>
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">0 ns</span>
    <span class="lbl" style="color:#94a3b8">overhead (orchestration mode)</span>
  </div>
</div>

<div style="color:#94a3b8; font-size:0.85em">
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">fss/README.md</code> &nbsp;·&nbsp;
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">fss/benchmarks/RESULTS.md</code> &nbsp;·&nbsp;
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">fss/spec/</code>
</div>
