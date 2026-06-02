---
marp: true
theme: fss
paginate: true
header: 'FSS · Federated Simulation Standard'
footer: 'v0.1 draft · 2026-05-27'
---

<!-- _class: lead -->

# FSS

## Federated Simulation Standard

A minimal, transport-neutral carrier protocol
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

**N simulators ⇒ N×M bridges**

Each reinvents: lifecycle, time, configuration,
events, bus traffic, discovery, wiring, codegen,
multi-language bindings.

</div>
<div>

<img src="diagrams/nm-bridges.svg" alt="N×M bridges" style="width:100%; max-width:300px; display:block; margin:0 auto"/>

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
| **SIL Kit** (Vector) | Open-source SiL; CAN/LIN/Ethernet; QEMU & FMU adapters | Bakes in the same bus protocols; not a generic carrier |
| **CDDL** (RFC 8610) | Concise schema language; tooling exists | Not a simulation standard — FSS *uses* it |
| **CBOR** (RFC 8949) | Self-describing binary; deterministic rules | Not a simulation standard — FSS *uses* it |

<div class="callout" style="margin-top:0.8em">
None of the simulation standards is the right shape for <strong>"any simulator, any vendor, any time, any data"</strong>.<br/>
The descriptor / encoding standards (CDDL, CBOR) are exactly the right building blocks — so FSS uses them rather than inventing more.
</div>

---

<!-- _class: section-divider -->

## The Idea

Bring your own data structure

---

## The pitch in one line

<div style="text-align:center; margin: 0.8em 0 0.4em">
  <div style="font-size:2.2em; font-weight:800; letter-spacing:-0.01em; color:#f8fafc; line-height:1.1">
    Bring your own data.
  </div>
</div>

<div class="callout green" style="margin: 0.4em 2em 0.4em; padding: 0.8em 1.2em; font-size:0.95em; color:#cbd5e1">
Describe it once.  Both sides build the same description independently and get the same 64-bit hash.  Dispatch is a single integer compare — and the data, if any, is just your struct.
</div>

<div class="cols" style="margin-top:0.6em">
<div>

**The data is yours.**  A flat C struct (or whatever your language calls it).  No wrapping.  No re-encoding.

**The description is portable.**  CDDL → CBOR.  IETF standards.  Already deployable.

**The dispatch is free.**  Both ends compute the same 64-bit hash from the canonical CBOR description.  No registry.  No coordination.

</div>
<div>

<div class="callout amber" style="margin:0; padding: 0.7em 1em">
After elaboration, on the hot path:<br/>
<br/>
<code style="font-size:0.85em">if (req-&gt;id == known_id) {<br/>
&nbsp;&nbsp;&nbsp;&nbsp;auto *p = req-&gt;data_ptr;<br/>
&nbsp;&nbsp;&nbsp;&nbsp;...<br/>
}</code>
<br/><br/>
That's it.  ~1.8 ns/call.
</div>

</div>
</div>

---

<!-- _class: section-divider -->

## The Carrier

The unit of FSS communication

---

## The carrier — normative ABI

The carrier is the **only normative bit**.  Everything else is convention.

```c
/* fss/carrier.h — header-only, no impl */
typedef struct fss_carrier {
    uint64_t  id;           /* content-addressed hash of the layout */
    void     *data_ptr;     /* flat payload (pointer in-process, offset on wire) */
    uint64_t  data_size;
    void     *meta_ptr;     /* CBOR layout descriptor */
    uint64_t  meta_size;
} fss_carrier_t;
```

<div class="cols" style="margin-top:0.5em">
<div>

**id at offset 0** — receiver dispatches with one 8-byte load.  No parsing.

**data** — flat bytes; your struct, or whatever the sender allocated.

</div>
<div>

**meta** — CBOR array of field descriptors.  Each entry names a field, its CDDL type, byte-offset, and byte-size within `data`.

</div>
</div>

<div class="callout green" style="margin-top:0.5em">
<code>id</code> is a 64-bit hash of the deterministic CBOR meta (e.g., FNV-1a-64).  RFC 8949 guarantees identical bytes for identical layouts — so both ends compute the same id independently, with no registry and no negotiation.
</div>

---

## Field types — a CDDL flat-layout profile

Field types are the **bottom layer**.  Atoms (next section) compose them into named, versioned semantic field shapes; protocols compose atoms into messages.

A field's type is a **CDDL fragment** (RFC 8610) in the atom's `wire`.  FSS invents no type vocabulary — it adds only the flat-layout mapping CDDL deliberately omits.

<div class="cols" style="margin-top:0.4em">
<div>

**CDDL types — the `wire` field:**
`uint .size N` / `int .size N` — N-byte LE integer
`float32` `float64` — IEEE 754 LE
`bool` — 1 byte
`bstr` — opaque bytes (`byte_size`)
`tstr` — UTF-8 (`byte_size`)

</div>
<div>

**FSS layout constructs — the `layout` field:**
`sub-meta` — a nested meta describing more of the **one** data region; carries no data bytes; excluded from the id hash.
`fss:local-ptr` — in-process pointer to outside bytes; `length_at` names the size field. Inlined to `bstr` on a wire transport.
`fss:local-ptr-nul` — same, NUL-terminated → `tstr`.

</div>
</div>

<div class="callout amber" style="margin-top:0.4em; font-size:0.88em">
CDDL describes values, not byte layout (RFC 8610 §2.2.3).  The flat-layout profile in <code>docs/spec/02-encodings.md</code> is FSS's only addition: a closed CDDL subset plus three layout constructs.  We reuse RFC 8610 + RFC 8949 rather than invent more.
</div>

---

## Example: a TLM transaction as a carrier

<div class="cols wide-left" style="margin-top:0.3em">
<div>

**The data region** — named atoms from the registry (see `known_carriers/tlm/transaction.jsonnet`):

```jsonnet
// TLM in-process layout — atoms from txn:: namespace
{ atom: txn.Address64, byte_offset: 0  }    // set by initiator
{ atom: txn.Command,   byte_offset: 8  }    // Read=0, Write=1
{ atom: txn.Length32,  byte_offset: 12 }
{ atom: txn.Data,      byte_offset: 16, byte_size: 8,
  layout: 'fss:local-ptr',
  attrs: { length_at: 'txn::Length32' } }   // in-process pointer
{ atom: txn.Status,    byte_offset: 24 }    // written by target
{ atom: core.Extensions }                       // sub-meta: no data bytes
```

**The C consumer** uses `FSS_TLM_OFF_*` offset constants and `fss_tlm_get_*` / `fss_tlm_set_*` accessor functions — no struct.

</div>
<div>

<div class="callout green" style="margin-bottom:0.5em; font-size:0.85em">
<strong>id</strong> = canonical-meta hash of the canonical CBOR meta.<br/>
Both endpoints build the same layout independently → same id → dispatch without coordination.
</div>

<div class="callout amber" style="font-size:0.85em; margin-bottom:0.5em">
The Jsonnet composition is <strong>never transmitted</strong> — it's the contract both sides compile against.  The C binding in <code>known_carriers/tlm/bindings/c/</code> honours it via offsets.
</div>

<div class="callout purple" style="font-size:0.85em">
<strong>Local vs serialisable.</strong>  <code>txn::Data</code> with layout <code>fss:local-ptr</code> is a pointer in-process (zero-copy).  A wire transport inlines those bytes and drops the layout — the wire form is a plain <code>bstr</code>.  Same atom, two regimes.
</div>

</div>
</div>

---

## Dispatch strategies — receiver's choice

Once dispatched, what does the receiver do with the bytes?  Three options, chosen independently by each receiver.

<div class="callout green" style="margin-top:0.3em">
<strong>1. Direct cast</strong> — <code>id</code> matches a layout the receiver was compiled against.<br/>
<small>Cast <code>data_ptr</code> to your struct.  Compile-time-known offsets.  No per-field work.  ~1.8 ns.</small>
</div>

<div class="callout amber" style="margin-top:0.4em">
<strong>2. Cached field offsets</strong> — <code>id</code> is unfamiliar; receiver knows which qnames it wants.<br/>
<small>Walk meta once on first call, cache <code>(qname → byte_offset)</code>.  Subsequent calls do one indirect read per field.  ~2.5 ns.</small>
</div>

<div class="callout" style="margin-top:0.4em">
<strong>3. Full meta decode each call</strong> — receiver caches nothing, walks the descriptor every time.<br/>
<small>Useful for generic routers and inspection tools.  Worst-case bound — substantially slower.</small>
</div>

<div class="small" style="color:#64748b; margin-top:0.4em; text-align:center; font-style:italic">
The sender's wire bytes are identical in all three cases.
</div>

---

<!-- _class: section-divider -->

## The Two Main Objects

Endpoints and transports

---

## Endpoints — owned by artefacts

<div class="cols">
<div>

An **artefact** is any FSS-deployable unit — a `.dylib`, a SystemC module, an FMU, a Rust crate.

Each artefact exposes one or more **endpoints**, looked up by name.  An endpoint is:

```c
/* fss/endpoint.h */
struct fss_endpoint {
    void           *self;     /* per-endpoint state */
    fss_receive_fn  receive;  /* called on delivery */
    fss_endpoint_t *peer;     /* bound peer; null=unbound */
};
```

`fss_node_t` is an opaque handle to an artefact instance.  Endpoints are resolved on it by name via `fss_get_endpoint(node, "socket")`.

</div>
<div>

**Crucially: transports do not host endpoints.**

```
Artefact A               Artefact B
┌──────────────┐         ┌──────────────┐
│  endpoint    │◄───────►│  endpoint    │
│  (self,      │  peer   │  (self,      │
│   receive)   │  link   │   receive)   │
└──────────────┘         └──────────────┘
        ▲                        ▲
        └──────── transport ─────┘
                  (routes between them)
```

The transport sets `a->peer = b` and `b->peer = a` during bind.  On `send`, it calls `peer->receive(peer->self, carrier)`.

</div>
</div>

---

## The transport ABI — a convention, not normative

The transport vtable collapses the N×M matrix between language bindings and transport implementations.

```c
/* fss/transport_abi.h — informative reference shape */
struct fss_transport {
    void *self;
    fss_node_t     *(*open)        (void *self, const char *name);
    void            (*close)       (void *self, fss_node_t *node);
    fss_endpoint_t *(*get_endpoint)(void *self, fss_node_t *node,
                                    const char *endpoint_name);
    void            (*bind)        (void *self,
                                    fss_endpoint_t *a, fss_endpoint_t *b);
    void            (*send)        (void *self,
                                    fss_endpoint_t *endpoint,
                                    fss_carrier_t  *carrier);
};
```

<div class="callout amber" style="margin-top:0.4em">
<strong>Informative, not normative.</strong>  The carrier struct is normative.  This vtable is the C convention for collapsing the matrix — a pure-Rust FSS stack would define its own equivalent rendezvous.
</div>

---

## The artefact ABI — what a .dylib must export

An FSS-deployable artefact exports exactly three C symbols:

```c
/* fss/artefact_abi.h */
FSS_EXPORT fss_node_t     *fss_create      (fss_transport_t *transport,
                                            const char      *name);
FSS_EXPORT void            fss_destroy     (fss_node_t *handle);
FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node,
                                            const char *endpoint_name);
```

<div class="cols" style="margin-top:0.5em">
<div>

**fss_create** — instantiate the artefact.  Receives the transport so it can store it, register internal endpoints, etc.

**fss_destroy** — tear down.

**fss_get_endpoint** — resolve a named endpoint.  Valid until `fss_destroy`.

</div>
<div>

<div class="callout green" style="font-size:0.88em">
Any source language can emit these three symbols.  The host program loads the .dylib and drives it entirely through this ABI — no shared headers required beyond <code>fss/artefact_abi.h</code>.  Informative reference shape; out-of-process transports (zenoh) don't use it.
</div>

</div>
</div>

---

## Atoms — named, versioned semantic field shapes

Three-tier layering: **field types (CDDL) → atoms → protocols**

<div class="layer-stack" style="margin: 0.4em auto 0.8em">
  <div class="layer layer-domain">
    <strong>Carrier shapes</strong> — atom compositions with magic ids and behaviour<br/>
    <small>FSS-owned: <code>core_protocols/</code> (config, sim-events) · externally-defined: <code>known_carriers/</code> (TLM/IEEE 1666.1)</small>
  </div>
  <div class="layer layer-standard">
    <strong>Atoms</strong> — named, versioned semantic field shapes<br/>
    <small>registry under <code>atoms/</code>; four namespaces: <code>fss::</code> <code>txn::</code> <code>config::</code> <code>sim::</code></small>
  </div>
  <div class="layer layer-transport">
    <strong>Field types (CDDL profile)</strong> — mechanical byte interpretation<br/>
    <small><code>uint .size N</code>, <code>bstr</code>, <code>tstr</code>, + <code>sub-meta</code> / <code>fss:local-ptr</code> layouts — <code>docs/spec/02-encodings.md</code></small>
  </div>
</div>

**Atom-definition shape** (each atom in the registry carries all of these):

```jsonnet
// Each atom is a Jsonnet object literal in atoms/<namespace>/<Name>.libsonnet
{
  qname:           '<namespace>::<Name>',  // e.g. "txn::Address64"
  version:         1,                       // bumped on incompatible change
  wire:            '<CDDL fragment>',        // e.g. 'uint .size 8', 'bstr'
  // byte_size:    N,                       // bstr / tstr only (variable-width)
  description:     '<prose>',
  // layout:       'sub-meta',              // FSS construct CDDL can't express
  // allowed_values: { Read: 0, Write: 1 }, // for enum atoms
  // mutable_by:   'initiator',             // "initiator"/"target"/"either"
  // read_by:      'both',                  // "initiator"/"target"/"both"
  // phase:        'request',               // "request"/"response"/"both"
}
```

Mutability / role / phase are **intrinsic to the atom**; protocols inherit them — they are not declared per-protocol.

---

## Protocols — atom compositions with magic ids

A **protocol** is an ordered atom composition with a **magic id** (the canonical-meta hash) and a behavioural specification.

**Excerpt from `known_carriers/tlm/transaction.jsonnet`:**

```jsonnet
// TLM carrier — atom composition with byte_offsets
{ atom: txn.Address64, byte_offset: 0  },  // mutable_by/read_by/phase from atom
{ atom: txn.Command,   byte_offset: 8  },
{ atom: txn.Status,    byte_offset: 24 },  // target writes; initiator reads
{ atom: core.Extensions }, // sub-meta extension hook (id-stable; no data bytes)
```

<div class="callout green" style="margin-top:0.4em; font-size:0.88em">
Mutability, role, and phase come from the atom registry — the Jsonnet composition lists only layout (byte_offset, with optional byte_size/layout overrides).  Both endpoints compute the same magic id independently from the same composition: no registry, no negotiation.
</div>

---

## `core::Extensions` — a sub-meta over the one data region

One carrier, one data region, one meta.  A hop attaches information by growing the data region and adding a **sub-meta** — a meta describing the new bytes — via **`core::Extensions`**.  It is metadata, not a nested carrier: no second data pointer, and the parent's id never moves.

```
core meta             → describes data[0..70]    ← the carrier id
└── core::Extensions   → sub-meta from hop C       → describes data[71..85]
    └── core::Extensions → sub-meta from hop B      → describes data[85..95]
        └── core::Extensions → sub-meta from hop A   → describes data[95..100]
```

**Id-stability rule** (normative, `docs/spec/01-carrier.md` §Identity): when hashing a meta, a `sub-meta` entry's nested content is **excluded**.  Extensions add meta + data; the carrier id never moves.  Dispatch stays stable end-to-end.

<div class="callout amber" style="margin-top:0.4em; font-size:0.88em">
<strong>Sealed protocols</strong> omit <code>core::Extensions</code>; hops MUST NOT attach extensions to them.  Newest hop is outermost; a hop that knows the chain may instead add one flat sub-meta.  Receivers walk the sub-meta chain after dispatch; unknown atoms are skipped safely.
</div>

---

<!-- _class: section-divider -->

## Two-Axis Architecture

N+M instead of N×M

---

## The two-axis split

Writing one language binding pairs with **all** transports.
Writing one transport pairs with **all** language bindings.

```
transport/
├── common/c/           ← the ABI (header-only INTERFACE library)
│   └── include/fss/
│       ├── carrier.h        normative struct
│       ├── endpoint.h       endpoint + node types
│       ├── transport_abi.h  transport vtable (informative)
│       └── artefact_abi.h   .dylib entry points (informative)
│
├── languages/          ← one per language, all see the same ABI
│   └── systemc/        (SystemC/TLM binding)
│
└── transports/         ← one per transport, all see the same ABI
    └── inproc/         (dlopen + dispatch; working POC)
```

<div class="callout green" style="margin-top:0.5em; text-align:center">
Adding a new language binding: write against <code>common/c/</code>.  Works with every existing transport.<br/>
Adding a new transport: same.  Works with every existing language binding.
</div>

---

## Three-layer view

<div class="layer-stack" style="margin: 1.2em auto">
  <div class="layer layer-domain">
    <strong>Language bindings</strong><br/>
    <small>languages/ — one per language: SystemC/TLM today, Rust / Python / FMI next</small>
  </div>
  <div class="layer layer-standard">
    <strong>Common C ABI</strong><br/>
    <small>abi/ — carrier + endpoint + transport vtable + module entry points</small>
  </div>
  <div class="layer layer-transport">
    <strong>Transport implementations</strong><br/>
    <small>transports/ — one per wire: in-proc today, Zenoh / FMI binary next</small>
  </div>
</div>

<div class="center small">
The ABI is the <strong>thin middle layer</strong>.  Language bindings live above it; transports live below it.  They never depend on each other.
</div>

---

<!-- _class: section-divider -->

## The Working Demo

Phase-2 round-trip via inproc transport

---

## What's running today

<div class="cols">
<div>

**Host program** (`examples/fss_load_probe/`):

1. Call `fss_inproc_transport_create("module.dylib")` — dlopen, resolve `fss_create` / `fss_destroy` / `fss_get_endpoint`.
2. `transport->open(name)` — instantiates the artefact.
3. `transport->get_endpoint(node, "socket")` — resolves the endpoint.
4. `transport->bind(ep, ep)` — self-bind (send → receive loop).
5. Allocate a 72-byte data buffer, fill via `fss_tlm_set_*` accessors, wrap in `fss_carrier_t`, call `transport->send`.

**Result:** carrier arrives at the bridge's receive function; b_transport executes on the SystemC kernel thread; response status written back in-place.

</div>
<div>

**Bridge module** (`examples/fss_sc_spi_memory/`):

- SystemC SPI memory model wrapped behind an FSS endpoint.
- Incoming carrier pushed to a queue; kernel-thread `SC_THREAD` drains it via `b_transport`.
- Uses psystemc's cross-thread-safe `notify(SC_ZERO_TIME)` for delta-cycle delivery.
- Exports `fss_create` / `fss_destroy` / `fss_get_endpoint` — loaded RTLD_LOCAL so its SystemC kernel is isolated from the host.

</div>
</div>

---

## Round-trip sequence

```
Host thread                         SystemC kernel thread (inside .dylib)
──────────────────────────────────  ─────────────────────────────────────
fss_carrier_t c = {
  .data_ptr = &tlm_payload,         (running sc_start; idle in keep-alive)
  .data_size = sizeof(…)
};
transport->send(ep, &c);
  → ep->peer->receive(self, &c)
      push(queue, &req)
      sc_event::notify(SC_ZERO_TIME) → wakes dispatch_thread
      cv.wait(done)                  b_transport(gp) executes
                                     response_status = OK
                                     cv.notify_one()
← returns to host thread
assert(payload.response_status == 0)
```

<div class="callout amber" style="margin-top:0.4em; font-size:0.88em">
The host and kernel threads never share a SystemC context.  The bridge queue is the only crossing point.  The DLL's RTLD_LOCAL means <code>sc_curr_simcontext</code> is invisible outside the .dylib.
</div>

---

## TLM accessors — what the binding gives you

No struct definition.  `known_carriers/tlm/bindings/c/include/fss/known_carriers/tlm.h` provides offset constants and `static inline` memcpy-based accessors:

<div class="cols" style="margin-top:0.3em">
<div>

**Offset constants** (match `known_carriers/tlm/transaction.jsonnet` byte_offsets):
```c
#define FSS_TLM_OFF_ADDRESS   0u
#define FSS_TLM_OFF_COMMAND   8u
#define FSS_TLM_OFF_LENGTH   12u
#define FSS_TLM_OFF_DATA     16u
#define FSS_TLM_OFF_STATUS   24u
#define FSS_TLM_DATA_SIZE    28u   /* core; core::Extensions is a sub-meta */
```

</div>
<div>

**Accessor functions** (no struct, no cast):
```c
uint64_t fss_tlm_get_address(const void *data);
void     fss_tlm_set_address(void *data, uint64_t v);

uint32_t fss_tlm_get_status (const void *data);
void     fss_tlm_set_status (void *data, uint32_t v);
/* …and _command, _length, _data_ptr */
```

</div>
</div>

<div class="callout amber" style="margin-top:0.4em; font-size:0.88em">
<strong>Hand-written, by design.</strong>  The accessors are written once against the composition's offsets (read from <code>tools/fss_compile.py</code>).  The Jsonnet (<code>known_carriers/tlm/transaction.jsonnet</code>) is the only layout claim; the C accessors honour it via offsets.  No generator dependency.
</div>

---

## DLL isolation — per-DLL SystemC kernel

Each artefact `.dylib` is loaded with `RTLD_LOCAL`.  Combined with a statically-linked SystemC:

<div class="cols" style="margin-top:0.4em">
<div>

```
host process
├── host program (no SystemC)
├── module_a.dylib  ──── RTLD_LOCAL
│     sc_curr_simcontext → kernel A
│     sc_start() running
└── module_b.dylib  ──── RTLD_LOCAL
      sc_curr_simcontext → kernel B
      sc_start() running
```

Multiple SystemC modules coexist in one host process, each with its own kernel, each ignorant of the others.

</div>
<div>

<div class="callout green" style="margin-bottom:0.4em; font-size:0.85em">
<strong>No shared kernel.</strong>  The host never calls <code>sc_start()</code>.  Each DLL's bootstrap thread runs its own kernel.
</div>
<div class="callout amber" style="font-size:0.85em">
<strong>psystemc required.</strong>  The cross-thread-safe <code>notify(SC_ZERO_TIME)</code> path is a psystemc extension.  Vanilla SystemC's <code>notify()</code> is not safe from external threads.
</div>

</div>
</div>

---

<!-- _class: section-divider -->

## Consuming a Carrier

Two ways in — known id, or resolve from the meta

---

## Consuming a carrier — receiver's choice

A receiver reads the flat data region one of two ways; it picks itself, and the format supports both:

<div class="cols" style="margin-top:0.4em">
<div>

**Known id — compile-time (the common case)**

Receiver recognises `carrier->id` ⇒ it already knows every offset.  Treat `data_ptr` as that layout; read/write directly.

```c
if (c->id == FSS_TLM_ID) {
    uint64_t a = fss_tlm_get_address(c->data_ptr);
    ...   // one compare, then fixed offsets
}
```

Federated models, protocol handlers, the hand-written `tlm` binding.  Accessors hand-written against the composition; **no generator**.

</div>
<div>

**Unknown id — runtime (generic agents)**

An inspector / router / bridge that didn't compile against this protocol walks the meta once: `qname → byte_offset`, cached by `(id, qname)`.

```c
off = resolve(c, "txn::Address64"); // cached
```

Protocol-independent: **one library per language**, not per protocol.  Written when the first generic consumer needs it.

</div>
</div>

<div class="callout green" style="margin-top:0.4em; font-size:0.88em">
A code generator (<code>gen-typed-c</code>) was prototyped and archived: transports never read fields, federated models have native structures, and a new model on a known carrier hand-writes a few accessors more cheaply than adopting a codegen toolchain.  <code>fss_compile.py</code> already gives offsets + id from the one source of truth.  Revisit only at many-protocols × many-languages scale.
</div>

---

<!-- _class: section-divider -->

## The Spec

Small by design

---

## Spec layout — `docs/spec/`

Seven flat files — brief enough to read in a sitting (~570 lines total):

```
docs/spec/
├── README.md            — TOC + orientation
├── 01-carrier.md        — carrier struct + meta entry shape + id computation
├── 02-encodings.md      — field types: CDDL flat-layout profile (normative)
├── 03-atoms.md          — formal atom structure + naming convention + registry
├── 04-protocols.md      — atom composition + behaviour + core::Extensions
├── 05-abi-conventions.md— transport ABI + artefact ABI (informative)
└── 06-conformance.md    — what's normative vs informative
```

<div class="cols" style="margin-top:0.5em">
<div>

**Normative** (`01`–`03`, plus `04` for `core::Extensions`):
- Carrier struct layout.
- Meta entry shape + id rule.
- Encoding-tag vocabulary.
- Atom definition shape + registry.

</div>
<div>

**Informative** (`04` protocol behaviour, `05`, `06`):
- Transport vtable + artefact ABI.
- Cross-carrier choreography.
- Conformance enumeration.

<div class="callout amber" style="margin-top:0.4em; font-size:0.8em">
The previous 13-file structure with subdirectories <code>carrier/</code>, <code>meta/</code>, <code>atoms/</code> was removed (recoverable from git history).
</div>

</div>
</div>

---

## What the spec standardises — and what it doesn't

<div class="cols" style="margin-top:0.3em">
<div>

**Normative (carrier spec):**

- The `fss_carrier_t` struct layout.
- The `id` computation rule (canonical-meta hash of deterministic CBOR meta).
- The field-type profile (CDDL subset + layout constructs) and semantics.
- The `mutable` and `length_at` field attributes.
- **Atoms** — the formal atom-definition shape, qname naming convention, and the `atoms/` registry.
- The `core::Extensions` recursive-wrapping mechanism and id-stability rule.

</div>
<div>

**Not standardised (intentionally):**

- How carriers cross a transport boundary (wire format is the transport's choice).
- The transport vtable shape (informative C convention).
- The artefact ABI entry-point shape (informative C convention).
- Module discovery / naming (transport-specific).
- Specific protocols and carrier shapes (under `core_protocols/` and `known_carriers/`; community-published).
- Language bindings (C is the reference; others define their own equivalents).

</div>
</div>

<div class="callout green" style="margin-top:0.5em">
<strong>Thin by design.</strong>  Everything normative fits in five header files and four markdown sections.  The rest is convention or ecosystem.
</div>

---

<!-- _class: section-divider -->

## Performance

FSS is not a fixed-cost layer

---

## Carrier dispatch cost — the four levels

| Dispatch strategy | ns/call | M calls/s | vs raw struct |
|-------------------|--------:|----------:|:-------------:|
| **L0** raw struct — no FSS, direct fnptr | **1.7** | **590** | baseline |
| **L1** carrier, id match — `if (id == known_id) { cast }` | **1.8** | **560** | +0.1 ns |
| **L2** carrier, cached field offsets — decode meta once | **2.5** | **400** | +0.8 ns |
| **L3** carrier, CBOR decode every call — no caching | **2 800** | **0.36** | ×1 600 |

<div class="callout green" style="margin-top:0.6em">
<strong>The fast path (L1) is within noise of a raw struct call.</strong>
The carrier mechanism is a 64-bit integer compare — the CPU cannot measure it.
L3 bounds the worst case (treating every call as if the layout is unknown).
</div>

<div class="small" style="color:#64748b; margin-top:0.5em">
M-series Apple silicon · RelWithDebInfo · medians of 10 runs · target work: bounds check + 1-byte <code>memcpy</code> into 64 KiB · iterations L0/L1/L2 = 10 M, L3 = 10 K.
</div>

---

## Transport overhead

| Transport | ns/call | M calls/s | Notes |
|-----------|--------:|----------:|-------|
| **In-proc** (port-bound) | **2.6** | **380** | one indirect call past L1 |
| **SystemC TLM-2.0**, native bind — no FSS | **3.3** | **300** | TLM-2.0 socket dispatch chain |
| **SystemC TLM-2.0**, FSS-orchestrated | **3.4** | **295** | FSS not in data path after elaboration |
| **SystemC + FSS wrapper** → bound port | **5.7** | **175** | TLM-2.0 + gp↔carrier translation |
| **FMI 3.0**, native | **5.0** | **200** | FMI itself costs ~5 ns |
| **FMI 3.0** + FSS-wrapped | **30** | **33** | layout cached on both sides; compact wire |
| **SystemC → FMI → plugin** | **56** | **18** | ~5 ns SC + ~30 ns FSS-FMI + translation |
| **Cross-process** via Zenoh TCP loopback | **101 000** | **0.0099** | Zenoh TCP ceiling, not FSS overhead |

<div class="callout green" style="margin-top:0.5em">
<strong>FSS-wrapped FMI is +25 ns over native FMI</strong> — the cost of wire serialisation.  After the first call, the layout is cached on both sides; no allocation in the hot path.
</div>

---

## Headline numbers

<div class="row" style="justify-content:center; flex-wrap:wrap; gap:1.4em; margin: 1.6em 0 0.8em">
  <div class="kpi green" style="padding: 1.4em 1.8em">
    <span class="num" style="font-size:2.4em">1.8 ns</span>
    <span class="lbl" style="font-size:0.95em">hash-id match<br/>(one 64-bit compare)</span>
  </div>
  <div class="kpi" style="padding: 1.4em 1.8em">
    <span class="num" style="font-size:2.4em">2.5 ns</span>
    <span class="lbl" style="font-size:0.95em">hash + cached<br/>field lookup</span>
  </div>
  <div class="kpi green" style="padding: 1.4em 1.8em">
    <span class="num" style="font-size:2.4em">295 M/s</span>
    <span class="lbl" style="font-size:0.95em">SystemC FSS-orchestrated<br/>(FSS not in data path)</span>
  </div>
</div>

---

<!-- _class: section-divider -->

## Status & What's Next

Phase 2 round-trip works

---

## What's done

<div class="cols">
<div>

**Spec & atoms:**
- ✅ `fss_carrier_t` normative struct + id rule + sub-meta exclusion
- ✅ Field-type profile — CDDL flat-layout (`docs/spec/02-encodings.md`)
- ✅ Transport vtable convention + artefact ABI
- ✅ Spec rewrite — 7 flat files (`docs/spec/01-carrier.md` … `06-conformance.md`)
- ✅ Atom registry rebuild — 4 namespaces (`fss::`, `txn::`, `config::`, `sim::`); no CCI namespace
- ✅ TLM carrier shape with atom-composition Jsonnet (`known_carriers/tlm/transaction.jsonnet`)
- ✅ C struct dropped — offset constants + accessor functions in `known_carriers/tlm/bindings/c/`

**Implementation:**
- ✅ CMake + CPM build (fetches deps on demand)
- ✅ In-proc transport (`dlopen` + dispatch)
- ✅ SystemC language binding (`languages/systemc/`)
- ✅ Hand-written C carrier binding (`known_carriers/tlm/bindings/c/`)
- ✅ Per-DLL kernel isolation (static SystemC + RTLD_LOCAL)

</div>
<div>

**Working demo (in-process round-trip):**
- ✅ `load_probe` host program sends TLM-shaped carrier via inproc transport using accessor functions
- ✅ `fss_sc_spi_memory.dylib` receives carrier, dispatches via psystemc cross-thread queue, responds in-place
- ✅ RTLD_LOCAL isolation verified — host has no SystemC; DLL has its own kernel
- ✅ ctest 1/1 green

**Examples (various states):**
- ✅ in-proc plugin
- ✅ SystemC TLM-2.0 wrapper
- ✅ FMI 3.0 FMU shell
- ✅ SystemC → FMI bridge
- ✅ SystemC ↔ Zenoh ↔ FMI (cross-process)
- ✅ TLM pingpong over Zenoh

</div>
</div>

---

## Open items

<div class="callout amber" style="margin-top:0.4em">
<strong>Simulation-lifecycle protocol</strong><br/>
<small><code>core_protocols/sim-events/</code> has a Jsonnet skeleton with explicit design-pending markers.  Multi-message phase choreography, time-grant negotiation, and mid-elaboration pause are all unresolved.  psystemc support for mid-elaboration pause is a prerequisite.</small>
</div>

<div class="callout green" style="margin-top:0.4em">
<strong>Generic meta resolver</strong><br/>
<small>For runtime-unknown carriers: a protocol-independent <code>qname → offset</code> resolver (cached by <code>id</code>), one small library per language, for inspectors / routers / bridges.  Codegen was prototyped and archived — hand-written accessors suffice for known carriers; revisit only at many-protocols × many-languages scale.</small>
</div>

<div class="callout" style="margin-top:0.4em">
<strong>More transports</strong><br/>
<small>Zenoh (cross-host pub/sub, SHM variant for sub-µs cross-process), FMI Binary (formalise the existing examples into a transport implementation).  Each new transport gets the full matrix of language bindings for free.</small>
</div>

<div class="callout purple" style="margin-top:0.4em">
<strong>Multi-artefact-per-library; wire transports</strong><br/>
<small>One artefact type per <code>.dylib</code> is the current reference convention.  A future optional <code>fss_artefact_manifest()</code> entry point would expose multiple types from one library.  Wire transports (zenoh, fmi-binary) follow once the protocols settle.</small>
</div>

---

<!-- _class: lead -->

## Discussion

<div style="margin-top:1em">

Source: `~/work/fss/`

</div>

<div class="row" style="justify-content:center; flex-wrap:wrap; gap:0.5em; margin: 1em 0">
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">5</span>
    <span class="lbl" style="color:#94a3b8">ABI headers<br/>(common/c/)</span>
  </div>
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">7</span>
    <span class="lbl" style="color:#94a3b8">spec files<br/>(docs/spec/)</span>
  </div>
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">+0.1 ns</span>
    <span class="lbl" style="color:#94a3b8">carrier overhead<br/>(fast path)</span>
  </div>
</div>

<div style="color:#94a3b8; font-size:0.85em">
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">abi/include/fss/</code> &nbsp;·&nbsp;
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">docs/spec/</code> &nbsp;·&nbsp;
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">transports/inproc/</code>
</div>
