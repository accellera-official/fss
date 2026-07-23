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

## The 3 concepts spine

<div class="callout green" style="margin: 0.6em 0 0.4em">
<strong>carrier</strong> — a data region + flat meta + content-addressed id.  The <em>only</em> universally-normative unit.
</div>

<div class="callout" style="margin: 0.4em 0">
<strong>endpoint</strong> — <code>{self, receive, send, send_ctx}</code>.  A symmetric handle owned by an artefact.  <code>receive</code> is installed by the artefact; <code>send</code>/<code>send_ctx</code> are installed by <code>attach</code> (as an initiator).
</div>

<div class="callout amber" style="margin: 0.4em 0">
<strong>transport</strong> — a loadable plugin (<code>dlopen</code>).  Hosts named channels; <code>attach</code> joins an endpoint in a role and installs <code>send</code>/<code>send_ctx</code> so delivery is a direct callback — transport off the hot path.
</div>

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
That's it.  ~2 ns/call.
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

**The data region** — the live `tlm_generic_payload` layout (see `known_carriers/tlm/transaction.jsonnet`): `core::TypeId` (the vtable marker) + shared `bus::` role atoms + inline fields:

```jsonnet
// TLM live layout — real tlm_generic_payload offsets (vtable at 0)
{ atom: core.TypeId,        byte_offset:  0, byte_size: 8 }  // vtable ptr; non_serializable
{ atom: bus.Locator,        byte_offset:  8, byte_size: 8 }  // address
{ atom: bus.Operation,      byte_offset: 16, byte_size: 4 }  // Read=0, Write=1
{ atom: bus.Data,           byte_offset: 24,
  layout: 'fss:local-ptr',
  attrs:  { length_at: 'bus::Length' } }      // in-process pointer
{ atom: bus.Length,         byte_offset: 32, byte_size: 4 }
{ atom: bus.Status,         byte_offset: 36, byte_size: 4 }  // target writes
{ atom: bus.DmiAllowed,     byte_offset: 40 }
{ atom: bus.ByteEnable,     byte_offset: 48, layout: 'fss:local-ptr',
  attrs:  { length_at: 'bus::ByteEnableLength' } }
{ atom: bus.ByteEnableLength, byte_offset: 56 }
{ atom: bus.StreamingWidth, byte_offset: 60 }
{ atom: { qname: 'tlm::GpOption', ... }, byte_offset: 64, byte_size: 4 } // inline
{ atom: core.Extensions }                    // sub-meta: no data bytes
```

Consumer uses `<P>_ID` + `<P>_META` from the generated header; field access via `fss_compile.py`-derived offsets.

</div>
<div>

<div class="callout green" style="margin-bottom:0.5em; font-size:0.85em">
<strong>id</strong> = canonical-meta hash of the canonical CBOR meta.<br/>
Both endpoints build the same layout independently → same id → dispatch without coordination.
</div>

<div class="callout amber" style="font-size:0.85em; margin-bottom:0.5em">
The Jsonnet composition is <strong>never transmitted</strong> — it's the contract both sides compile against.  <code>fss_compile.py --emit-c-header</code> emits only <code>&lt;P&gt;_ID</code> + <code>&lt;P&gt;_META</code>; no hand-written accessor header.
</div>

<div class="callout purple" style="font-size:0.85em">
<strong>Local vs serialisable.</strong>  <code>bus::Data</code> with layout <code>fss:local-ptr</code> is a pointer in-process (zero-copy).  A wire transport inlines those bytes and drops the layout — the wire form is a plain <code>bstr</code>.  Same atom, two regimes.
</div>

</div>
</div>

---

## Dispatch strategies — receiver's obligation

A receiver **MUST identify-or-reject** before consuming data bytes.  Two mandated paths; a third for performance.

<div class="callout green" style="margin-top:0.3em">
<strong>Path A — Known id (compile-time fast path)</strong> — <code>id</code> matches a layout the receiver was compiled against.<br/>
<small>One integer compare, then fixed-offset reads.  No per-field work.  ~1.8 ns.  A permitted optimisation (MAY).</small>
</div>

<div class="callout amber" style="margin-top:0.4em">
<strong>Path B — Resolve by meta (mandatory interop floor)</strong> — <code>id</code> is unfamiliar; resolve needed fields by qname from the carrier meta.<br/>
<small>Walk meta once, cache <code>(id, qname → byte_offset)</code>.  Subsequent calls do one lookup per field.  ~2.5 ns.  Every conforming consumer MUST support this.</small>
</div>

<div class="callout" style="margin-top:0.4em">
<strong>Reject if neither</strong> — carrier whose id is unrecognised AND whose meta does not contain a required field MUST be rejected.<br/>
<small>Never reinterpret unknown bytes at guessed offsets.  Conformance requirement (06-conformance.md §7).</small>
</div>

<div class="small" style="color:#64748b; margin-top:0.4em; text-align:center; font-style:italic">
The sender's wire bytes are identical in all cases.  Path B is the floor; Path A is the optimisation.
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

Each artefact exposes one or more **endpoints**, looked up by name.  An endpoint is symmetric — same callback type for inbound and outbound:

```c
/* fss/endpoint.h */
typedef int (*fss_carrier_fn)(void *self, fss_carrier_t *carrier);

struct fss_endpoint {
    void           *self;      /* inbound context (artefact)  */
    fss_carrier_fn  receive;   /* inbound; installed by artefact */
    fss_carrier_fn  send;      /* outbound; installed by bind; NULL=unbound */
    void           *send_ctx;  /* outbound context (transport) */
};
```

`fss_node_t` is an opaque handle to an artefact instance.  Endpoints are resolved on it by name via `fss_get_endpoint(node, "socket")`.

</div>
<div>

**Crucially: transports do not host endpoints.**

```
Artefact A                  Artefact B
┌─────────────────┐         ┌─────────────────┐
│  endpoint       │         │  endpoint        │
│  (self,receive) │──send──►│  (self,receive)  │
│  send/send_ctx  │◄────────│  send/send_ctx   │
└─────────────────┘         └─────────────────┘
         ▲                           ▲
         └────────── transport ──────┘
              (attach INITIATOR installs send/send_ctx)
```

`attach(ch, local, INITIATOR)` installs `local->send`/`send_ctx` on a channel.  Delivery: `ep->send(ep->send_ctx, carrier)`.

</div>
</div>

---

## The transport ABI — normative for the dlopen family

The transport vtable collapses the N×M matrix between language bindings and transport implementations.

```c
/* fss/transport_abi.h — normative for binary-loader (dlopen) transports */
typedef enum { FSS_ROLE_INITIATOR = 0, FSS_ROLE_TARGET = 1 } fss_role;
typedef struct fss_channel fss_channel_t;   /* opaque, transport-private */

struct fss_transport {
    void *self;
    /* channel: create/find a named channel; round_trip picks write-back shape,
       owner=1 creates the 1:1 medium / owner=0 attaches (retry until up) */
    fss_channel_t  *(*channel) (void *self, const char *name, int round_trip,
                                int owner, const uint64_t *carrier_hints, size_t n);
    /* attach: join local to a channel in a role.  INITIATOR installs
       local->send/send_ctx; TARGET installs local as the receive sink. */
    int             (*attach)  (void *self, fss_channel_t *ch,
                                fss_endpoint_t *local, fss_role role);
    /* send_to: one-shot deliver to a channel; no standing attach */
    int             (*send_to) (void *self, fss_channel_t *ch, fss_carrier_t *carrier);
    /* NO transport->send: delivery is ep->send(ep->send_ctx, carrier).
       Node construction is the placement facility's job, not the transport's. */
};
```

<div class="callout amber" style="margin-top:0.4em">
<strong>Normative for the dlopen family.</strong>  Artefacts and transports built independently and loaded into one process MUST agree on this ABI.  A pure-Rust FSS stack is free to define its own rendezvous; it interoperates only at the carrier level.
</div>

<div class="callout" style="margin-top:0.4em">
<strong>Standard vtable, opaque config — the residual seam.</strong>  The agent already <code>dlopen</code>s a transport it never linked and drives it through this vtable alone.  Still <em>not</em> standard: the <code>create()</code> session config-string grammar (empty for shm vs <code>"connect=…"</code> zenoh) is a per-transport dialect the caller must know.  Direction: promote the structural selectors (transport, channel, role) to <strong>atoms</strong>, keep a free-form JSON tail for medium-specific setup — the shape the breadcrumb already has.
</div>

---

## The artefact ABI — what a .dylib must export

An FSS-deployable artefact exports exactly three C symbols:

```c
/* fss/artefact_abi.h — normative for binary-loader transports */
FSS_EXPORT fss_node_t     *fss_create      (fss_transport_t *transport,
                                            const char      *name);
FSS_EXPORT void            fss_destroy     (fss_node_t *handle);
FSS_EXPORT fss_endpoint_t *fss_get_endpoint(fss_node_t *node,
                                            const char *endpoint_name);
/* NO fss_start — lifecycle is a sim::event carrier sent to fss/sim */
```

<div class="cols" style="margin-top:0.5em">
<div>

**fss_create** — instantiate and park in the bind window (no `sc_start`).  Receives the transport; stores it, registers internal endpoints.

**fss_destroy** — tear down.

**fss_get_endpoint** — resolve a named endpoint.  Valid until `fss_destroy`.  Also resolves the standard endpoints with well-known names `fss/sim`, `fss/config`, and `fss/time`.

</div>
<div>

<div class="callout green" style="font-size:0.88em">
Any source language can emit these three symbols.  The host loads the .dylib and drives it through this ABI — no shared headers beyond <code>fss/artefact_abi.h</code>.  Lifecycle is a <strong>protocol</strong>: send a <code>sim::event{Started}</code> carrier to the <code>fss/sim</code> standard endpoint; the binding drives <code>sc_start</code>.  This is the <strong>universal create path</strong>: every transport's <code>open("&lt;node&gt;=&lt;path&gt;")</code> dlopens + <code>fss_create</code>s the artefact — the deployment mode only changes <em>where</em> (host process / receiver process / remote host) and whether a process is forked first.
</div>

</div>
</div>

---

## Atoms — named, versioned semantic field shapes

Three-tier layering: **field types (CDDL) → atoms → protocols** — split into a **logical** layer (atoms: reusable semantic roles + meaning vocabulary) and a **physical** layer (carrier shapes: concrete byte layout, offset, width, effective enum encoding).

<div class="layer-stack" style="margin: 0.4em auto 0.8em">
  <div class="layer layer-domain">
    <strong>Carrier shapes</strong> <em style="color:#94a3b8">(physical layer)</em> — atom compositions with magic ids and behaviour<br/>
    <small>FSS-owned: <code>protocols/</code> (config, sim-events, time-sync, control) · externally-defined: <code>known_carriers/</code> (TLM/IEEE 1666.1) — concrete offset, width, effective enum encoding</small>
  </div>
  <div class="layer layer-standard">
    <strong>Atoms</strong> <em style="color:#94a3b8">(logical layer)</em> — named, versioned semantic roles + meaning vocabulary<br/>
    <small>registry under <code>atoms/</code>; six namespaces: <code>core::</code> <code>bus::</code> <code>config::</code> <code>sim::</code> <code>time::</code> <code>control::</code> — <code>core::</code> holds cross-cutting Extensions (the sub-meta marker); e.g. <code>bus::Operation</code> = Read/Write/Ignore meaning, width-agnostic; <code>control::Transport</code> = the per-edge transport name</small>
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
  qname:            '<namespace>::<Name>',   // e.g. "bus::Locator"
  version:          1,                        // bumped on incompatible change
  wire:             '<CDDL fragment>',         // e.g. 'uint', 'uint .size 8', 'bstr'
  description:      '<prose>',
  // default_encoding: { Read: 0, Write: 1 }, // enum atoms: meaning→wire value
  // layout:        'sub-meta',               // FSS construct CDDL can't express
  // mutable_by:    'initiator',              // "initiator"/"target"/"either"
  // read_by:       'both',                   // "initiator"/"target"/"both"
  // phase:         'request',               // "request"/"response"/"both"
}
```

Enum atoms carry `default_encoding`; compositions MAY override with `encoding` (e.g. CAN rtr).  `allowed_values` is retired.  Mutability / role / phase are **intrinsic to the atom**; protocols inherit them.

<div class="callout" style="margin-top:0.4em">
<strong>Why these atoms — the whole point.</strong>  The mechanism is neutral: it carries whatever atoms are declared.  <em>Interoperability</em> is the sole criterion for choosing them, and it is the working group's standing job.  The failure to design against: two simulators that implement the same feature the same way, but label it with <em>different</em> atoms — unbridgeable for no reason.  Granularity (coarser = fewer matches; finer = bigger shared vocabulary) is the live design axis.
</div>

---

## Protocols — atom compositions with magic ids

A **protocol** is an ordered atom composition with a **magic id** (the canonical-meta hash) and a behavioural specification.

**Excerpt from `known_carriers/tlm/transaction.jsonnet`** (the live TLM-2.0 GP layout):

```jsonnet
// TLM carrier — core::TypeId marker + shared bus:: role atoms + inline fields
{ atom: core.TypeId,    byte_offset:  0, byte_size: 8 },  // vtable ptr → zero-copy fast path
{ atom: bus.Locator,    byte_offset:  8, byte_size: 8 },  // mutable_by/read_by from atom
{ atom: bus.Operation,  byte_offset: 16, byte_size: 4 },  // default_encoding: Read=0,Write=1
{ atom: bus.Data,       byte_offset: 24, layout: 'fss:local-ptr', attrs: { length_at: 'bus::Length' } },
{ atom: bus.Length,     byte_offset: 32, byte_size: 4 },
{ atom: bus.Status,     byte_offset: 36, byte_size: 4 },  // target writes; initiator reads
// ... DmiAllowed, ByteEnable, ByteEnableLength, StreamingWidth, tlm::GpOption (inline)
{ atom: core.Extensions },  // sub-meta extension hook (id-stable; no data bytes)
```

<div class="callout green" style="margin-top:0.4em; font-size:0.88em">
Mutability, role, and phase come from the atom registry.  Protocol-specific non-reusable fields (e.g. <code>tlm::GpOption</code>, <code>can::Ide</code>) are defined <strong>inline</strong> in the composition — not as registry atoms.  Both endpoints compute the same magic id independently: no registry, no negotiation.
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
abi/                ← the ABI (normative for dlopen family)
└── include/fss/
    ├── carrier.h        normative struct
    ├── endpoint.h       endpoint + node types
    ├── transport_abi.h  transport vtable (normative for dlopen)
    └── artefact_abi.h   .dylib entry points (normative for dlopen)

reference/languages/    ← one per language, all see the same ABI
├── core-c/             (carrier-agnostic C helpers: meta, wire, hash)
├── systemc-tlm/        (SystemC/TLM binding)
├── rust/  fmi/  python/   (cdylib / FMU / ctypes bindings)
└── python-loader/      (embeds CPython → a .py model is a dlopen'd artefact)

reference/transports/   ← one per transport, all see the same ABI
├── inproc/             (identity send; in-process)
├── shm/                (shared-memory ring + reply-ring, cross-process)
└── zenoh/              (query-reply + pub-sub, network / cross-host)
```

<div class="callout green" style="margin-top:0.5em; text-align:center">
Adding a new language binding: write against <code>abi/</code>.  Works with every existing transport.<br/>
Adding a new transport: same.  Works with every existing language binding.
</div>

---

## Three-layer view

<div class="layer-stack" style="margin: 1.2em auto">
  <div class="layer layer-domain">
    <strong>Language bindings</strong><br/>
    <small>reference/languages/ — SystemC/TLM today; Rust / Python / FMI bindings are demand-driven (not yet built)</small>
  </div>
  <div class="layer layer-standard">
    <strong>Common C ABI</strong><br/>
    <small>abi/ — carrier + endpoint + transport vtable + artefact entry points (normative for dlopen family)</small>
  </div>
  <div class="layer layer-transport">
    <strong>Transport implementations</strong><br/>
    <small>reference/transports/ — one per wire: inproc + shm + zenoh built, FMI binary next</small>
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

**Host program** (`reference/examples/tools/fss_load_probe/`):

1. Call `fss_inproc_transport_create("module.dylib")` — dlopen, resolve `fss_create` / `fss_destroy` / `fss_get_endpoint`.
2. `transport->open(name)` — instantiates the artefact (parks in bind window).
3. `transport->get_endpoint(node, "socket")` — resolves the data endpoint.
4. `transport->bind(ep_data, "socket")` — installs `ep_data->send/send_ctx`.
5. `transport->send_to("…/fss/sim", started_carrier)` — delivers lifecycle start.
6. Allocate carrier data buffer, fill via offset constants from the generated header, wrap in `fss_carrier_t`, call `ep_data->send(ep_data->send_ctx, &c)`.

**Result:** carrier arrives at the bridge's receive function; b_transport executes on the SystemC kernel thread; response status written back in-place.

</div>
<div>

**Bridge module** (`reference/examples/fss-artefacts/fss_spi_memory_systemc/`):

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
ep->send(ep->send_ctx, &c);
  → ep->receive(ep->self, &c)    // installed by bind: in-proc 1:1 → identity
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

## Consuming TLM fields — Path A (known id)

No hand-written struct and no hand-written accessor header.  `fss_compile.py --emit-c-header` generates a carrier header with the id constant and canonical meta bytes:

<div class="cols" style="margin-top:0.3em">
<div>

**Generated header** (from `known_carriers/tlm/transaction.jsonnet`):
```c
/* fss/known_carriers/tlm_id.h — generated; do not edit */
#define FSS_TLM_ID  UINT64_C(0xb22e5166992195b9)
extern const uint8_t FSS_TLM_META[];
extern const uint32_t FSS_TLM_META_SIZE;
```

**Path A — known id (compiled-against layout):**
```c
if (c->id == FSS_TLM_ID) {
    /* offsets from the Jsonnet composition; e.g. Locator at 0 */
    uint64_t addr;
    memcpy(&addr, (uint8_t*)c->data_ptr + 0, 8);
    ...
}
```

</div>
<div>

**Path B — meta resolve (runtime unknown):**
```c
/* resolve qname → byte_offset from c->meta_ptr;
 * cache result keyed by (id, qname) */
off = resolve(c, "bus::Locator");  // cached after first call
```

<div class="callout amber" style="margin-top:0.4em; font-size:0.85em">
<strong>No hand-written <code>tlm.h</code> accessor file.</strong>  The Jsonnet composition (<code>known_carriers/tlm/transaction.jsonnet</code>) is the single layout source of truth; <code>fss_compile.py</code> derives offsets + id.  Consumers write offset-based access directly (Path A) or use the meta resolver (Path B).
</div>

</div>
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

Path A (known id) or Path B (resolve from meta) — reject if neither

---

## Consuming a carrier — identify-or-reject

A receiver MUST identify a carrier before consuming it.  Two paths — pick one per carrier type; the meta path is the mandatory floor.

<div class="cols" style="margin-top:0.4em">
<div>

**Path A — Known id (the common case)**

Receiver recognises `carrier->id` ⇒ it already knows every offset.

```c
if (c->id == FSS_TLM_ID) {
    uint64_t addr;
    memcpy(&addr, (uint8_t*)c->data_ptr + 0, 8);
    ...   // one compare, then fixed offsets
}
```

Protocol handlers compiled against a known carrier.  Offsets derived from the Jsonnet composition via `fss_compile.py`.  **No hand-written accessor header** — direct offset arithmetic.

</div>
<div>

**Path B — Resolve by meta (mandatory floor)**

Unrecognised id: resolve needed fields by qname from the meta, cache by `(id, qname)`.

```c
off = resolve(c, "bus::Locator"); // cached
```

Protocol-independent: **one library per language**, not per protocol.  Every conforming consumer MUST implement this.  Unknown id with no resolvable required field → MUST reject.

</div>
</div>

<div class="callout green" style="margin-top:0.4em; font-size:0.88em">
A code generator (<code>gen-typed-c</code>) was prototyped and archived: transports never read fields, federated models have native structures, and a new model on a known carrier uses offset arithmetic more cheaply than adopting a codegen toolchain.  <code>fss_compile.py</code> already gives offsets + id from the one source of truth.  Revisit only at many-protocols × many-languages scale.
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
├── 05-abi-conventions.md— transport ABI + artefact ABI (normative for dlopen)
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

**Normative for dlopen family** (`05`):
- Transport vtable + artefact ABI.

**Informative** (`05` — cross-transport, `06`):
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

**Normative for the dlopen transport family:**
- Transport vtable shape (`05-abi-conventions.md`).
- Artefact ABI entry-point shape (`05-abi-conventions.md`).

</div>
<div>

**Not standardised (intentionally):**

- How carriers cross a transport boundary (wire format is the transport's choice).
- Module discovery / naming (transport-specific).
- Specific protocols and carrier shapes (under `protocols/` and `known_carriers/`; community-published).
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

The cost that matters is the **per-hop carrier hand-off**, and it is small (16 B carrier, `transport_bench`):

| Path | ns/send | M send/s |
|------|--------:|---------:|
| **In-proc** (`send = peer->receive`, live fast path) | **2.2** | **450** |
| **Shared memory**, cross-process (semaphore doorbell) | **685** | **1.5** |

<div class="callout green" style="margin-top:0.5em">
<strong>In-proc interop is a function-pointer call</strong> — 2.2 ns, within noise of a raw struct; on the fast path (id match → cast) zero data-path overhead.  A meta-resolving receiver pays one cached-offset lookup per field, a few ns.  Cost appears only at a real boundary (shm ~685 ns, doorbell-bound; the 16 B copy is ~4 ns).
</div>

<div class="callout amber" style="margin-top:0.5em">
<strong>Whole-federation throughput is a <em>separate</em> matter — not an FSS cost.</strong>  End-to-end rate is set by the simulators and the time-sync protocol: every node advances on its own clock thread and the federation steps in lockstep windows, so per frame it is a handful of cross-thread wake-ups (tens of µs), the same whether neighbours share a language or not.  The full example runs end-to-end in all 576 configs at order tens of thousands of frames/s in-proc — an existence result, not an FSS benchmark.
</div>

---

## Combining models is the payoff

An artefact wraps a simulator and may build **several models** in it.  Same three CAN models, in-process, three arrangements (approximate — loaded laptop, read as orders of magnitude):

| Same 3 models, one process | µs/txn | vs native |
|----------------------------|-------:|----------:|
| Native SystemC, TLM binds (**no FSS**) | **~2** | 1× |
| One artefact, one kernel (combined, internal FSS edges) | **~7** | ~4× |
| Three artefacts, three kernels (federated) | **~70** | ~35× |

<div class="callout green" style="margin-top:0.5em">
Federating across kernels costs the cross-thread doorbell + windowed time-sync on every hop (~70 µs).  <strong>Combining models in one kernel removes both</strong> (one clock; same-thread fast path = direct <code>b_transport</code>) — roughly an order of magnitude cheaper.  Not <em>free</em> vs native TLM (~3–4×: each frame still crosses ~3 real carrier hand-offs, and a foreign frame is materialised into a payload) — but interoperability stays within a small factor of native.  <strong>You pay for federation only when you actually federate.</strong>
</div>

---

## Headline numbers

<div class="row" style="justify-content:center; flex-wrap:wrap; gap:1.4em; margin: 1.6em 0 0.8em">
  <div class="kpi green" style="padding: 1.4em 1.8em">
    <span class="num" style="font-size:2.4em">2.2 ns</span>
    <span class="lbl" style="font-size:0.95em">in-proc send<br/>(function-pointer call)</span>
  </div>
  <div class="kpi" style="padding: 1.4em 1.8em">
    <span class="num" style="font-size:2.4em">685 ns</span>
    <span class="lbl" style="font-size:0.95em">cross-process send<br/>(shm, doorbell-bound)</span>
  </div>
  <div class="kpi green" style="padding: 1.4em 1.8em">
    <span class="num" style="font-size:2.4em">576/576</span>
    <span class="lbl" style="font-size:0.95em">matrix cells green<br/>(4 langs × 3 transports)</span>
  </div>
</div>

---

## Assembling a federation

<div class="cols">
<div>

**Roles** (ring-3, non-normative):

- **Orchestrator** — holds the *plan* and drives; never touches a channel itself.
- **Agent** — one generic, artefact-agnostic body + a per-language model loader.  Owns `main`; loads its control transport from a standard breadcrumb; constructs and binds only as instructed.
- **Launcher** — brings an agent into being (fork / `exec` / `ssh`); injects the breadcrumb.  Outside the standard.

</div>
<div>

**The flow:**

1. Launcher spawns an agent, injecting a **standard breadcrumb**: `{"transport":"<name>","config":"<create() string>"}` — the transport is a **name** (`fss_transport_name()`, e.g. `"shm"`), resolved to a plugin the same way a data edge is; delivered as `--fss-parent '<json>'` on the CLI (for a forked agent) or via `fss_topology_transport_init(A, breadcrumb)` (for a dlopen'd model).
2. Agent resolves the transport name to a plugin (`libfss_<name>.<ext>`, confirmed via `fss_transport_name()`), calls its `create()` with the config string, and phones home.  The orchestrator drives it over the **standard `control::instr` carrier** (round-trip: `control::Status` is `mutable_by:'target'`; same reply pattern as `config::Status`).
3. Over that path the orchestrator **selects a transport per data edge by name** (`control::Transport` carries `fss_transport_name()`: `"inproc"` / `"shm"` / `"zenoh"`); the agent resolves the name to a plugin `libfss_<name>.<ext>` and `dlopen`s it lazily — adding a transport is a new plugin on the path, no recompile.

</div>
</div>

<div class="callout green" style="margin-top:0.4em">
<strong>Standard vs not.</strong>  The four ABIs are the standard; the breadcrumb convention and the <code>control::instr</code> carrier (with its <code>control::</code> op vocabulary) are now also standard.  The launcher, where a participant is placed, and the <em>plan</em> (which edges the orchestrator wires, in what order) are the runtime's own affair — non-normative.
</div>

---

<!-- _class: section-divider -->

## Status & What's Next

Refactor to display the model: done — 576-cell agent matrix green

---

## What's done

<div class="cols">
<div>

**Spec & atoms:**
- ✅ `fss_carrier_t` normative struct + id rule + sub-meta exclusion
- ✅ Field-type profile — CDDL flat-layout (`docs/spec/02-encodings.md`)
- ✅ Transport vtable + artefact ABI (normative for dlopen family)
- ✅ Spec rewrite — 7 flat files (`docs/spec/01-carrier.md` … `06-conformance.md`)
- ✅ Atom registry rebuild — 6 namespaces (`core::`, `bus::`, `config::`, `sim::`, `time::`, `control::`); width-agnostic role atoms (`bus::Locator`, `bus::Operation`, `bus::Length`)
- ✅ TLM carrier — 10-field faithful TLM-2.0 GP (`known_carriers/tlm/transaction.jsonnet`)
- ✅ Framework-native CAN carriers — 8 in all (`known_carriers/canbus/`): each framework's own hop-1 register-write (`tlm::transaction` / `fmireg::write` / `rustreg::write` / `pyreg::write`) and hop-2 CAN frame (`sccan::frame` / `fmican::frame` / `rustcan::frame` / `pycan::frame`), all reusing `bus::` roles (+ inline `can::Ide`), distinct byte layouts, read by any receiver via meta — no bridge
- ✅ Endpoint ABI: unified `fss_carrier_fn`; `{self, receive, send, send_ctx}` (no `peer`); transport vtable: `channel/attach/send_to` (no `transport->send`; `attach` takes a role: INITIATOR installs send, TARGET installs the sink)
- ✅ Lifecycle as protocol: `sim::event` to the `fss/sim` standard endpoint (no `fss_start` ABI verb)

**Implementation:**
- ✅ CMake + CPM build (fetches deps on demand)
- ✅ In-proc transport (`dlopen` + dispatch; `bind` + `send_to`)
- ✅ SHM transport (cross-process; shallow-copy ring + named-semaphore doorbell; `ctest fss_shm_can`)
- ✅ SystemC language binding (`reference/languages/systemc-tlm/`)
- ✅ Per-DLL kernel isolation (static SystemC + RTLD_LOCAL)

</div>
<div>

**Working demo — the CAN platform matrix:**
- ✅ Data-driven orchestrator engine (`reference/runtime/orchestrator/engine.c`) + generic agents (`reference/runtime/agent-core`); launcher injects a standard breadcrumb (`--fss-parent`) to select the control transport; standard `control::instr` carrier (FSS_CONTROL_ID/META) replaces the old private raw carrier
- ✅ Full **576-cell** matrix green: init × ctrl × dev ∈ {SystemC, Rust, Python, FMI} × hop1 × hop2 ∈ {inproc, shm, zenoh}. The initiator writes the controller's **registers** (hop 1); the controller builds a **CAN frame** (hop 2). Each framework emits its **own native carrier** on each hop it sends (8 distinct layouts), all `bus::`-composed, so every receiver reads any sender by resolving `bus::` qnames from the carrier's meta in its `receive` shim — **no bridge**, every one of the 576 cells interoperating from its native representation
- ✅ Control transport bootstraps orchestrator↔agent via breadcrumb; per-edge data transport is then chosen **by name** over the control path (`control::Transport` → lazy `dlopen`) — all 3 transports (inproc/shm/zenoh) selectable per edge, e.g. shm on one hop and zenoh on another in one run
- ✅ Reference `platform_host.c` oracle 256/256, untouched
- ✅ Minimal path also intact: `load_probe` in-proc round-trip, RTLD_LOCAL kernel isolation

**Examples (various states):**
- ✅ in-proc plugin
- ✅ SystemC TLM-2.0 wrapper
- ✅ FMI 3.0 FMU shell
- ✅ SystemC → FMI bridge
- ✅ Zenoh transport (query/reply + pub/sub) + cross-process request/reply round-trip
- ✅ TLM b_transport over Zenoh (model-as-target) — pointer payload inlined by the generic carrier serializer
- ⬜ SystemC-model-as-initiator over the wire — needs the initiator_stub to emit the flat form (planned)

</div>
</div>

---

## Open items

<div class="callout amber" style="margin-top:0.4em">
<strong>Simulation-lifecycle protocol</strong><br/>
<small><code>protocols/sim-events/</code> has a Jsonnet skeleton with explicit design-pending markers.  Multi-message phase choreography, time-grant negotiation, and mid-elaboration pause are all unresolved.  psystemc support for mid-elaboration pause is a prerequisite.</small>
</div>

<div class="callout green" style="margin-top:0.4em">
<strong>Generic meta resolver</strong><br/>
<small>For runtime-unknown carriers (Path B): a protocol-independent <code>qname → offset</code> resolver (cached by <code>id</code>), one small library per language, for inspectors / routers / bridges.  Codegen was prototyped and archived — direct offset arithmetic against the Jsonnet-derived offsets suffices for known carriers (Path A); revisit only at many-protocols × many-languages scale.</small>
</div>

<div class="callout" style="margin-top:0.4em">
<strong>More transports</strong><br/>
<small>Zenoh (cross-host pub/sub + query/reply) and shared-memory are built; FMI Binary (formalise the existing examples into a transport implementation) is next.  Each new transport gets the full matrix of language bindings for free.</small>
</div>

<div class="callout purple" style="margin-top:0.4em">
<strong>Multi-artefact-per-library; wire transports</strong><br/>
<small>One artefact type per <code>.dylib</code> is the current reference convention.  A future optional <code>fss_artefact_manifest()</code> entry point would expose multiple types from one library.  Wire transports: zenoh is built; fmi-binary follows.</small>
</div>

---

<!-- _class: lead -->

## Discussion

<div style="margin-top:1em">

Source: `~/work/fss/`

</div>

<div class="row" style="justify-content:center; flex-wrap:wrap; gap:0.5em; margin: 1em 0">
  <div class="kpi" style="background:rgba(255,255,255,0.1); border-color:#38bdf8">
    <span class="num" style="color:#f8fafc">4</span>
    <span class="lbl" style="color:#94a3b8">ABI headers<br/>(abi/include/fss/)</span>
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
<code style="background:rgba(255,255,255,0.1); color:#bfdbfe">reference/transports/inproc/</code>
</div>
