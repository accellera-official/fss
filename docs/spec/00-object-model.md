# 00 — Object model

FSS is built from six object kinds.  This section names each kind,
states what it is, and describes how they compose.  The other spec
sections detail the data structures those objects exchange.

## Object kinds

### Carrier

A **carrier** is the unit of FSS communication: a 40-byte header
(`fss_carrier_t`) referencing a flat data region (`data_ptr` /
`data_size`) and a self-describing layout descriptor (`meta_ptr` /
`meta_size`).  Its `id` is the hash of its meta — both a type tag
and an equality key.  See [01-carrier.md](01-carrier.md).

A carrier has two forms:

- **Live form** — `data_ptr` references a live in-memory C++ object;
  the carrier meta carries `core::TypeId` (a non-serialisable marker
  at offset 0 of the object) that makes the live id differ from the
  flat id.  Valid in-process only.
- **Flat form** — `data_ptr` references a plain byte buffer;
  `core::TypeId` is absent (or has been dropped and the meta
  re-hashed).  The product of any wire transport.  See
  [02-encodings.md](02-encodings.md) §`core::TypeId`.

### Endpoint

An **endpoint** is a carrier sink (inbound `receive` callback) and,
once bound, a carrier source (outbound `send` callback).  The artefact
that owns the endpoint installs `receive`; the transport installs
`send` / `send_ctx` at bind time.  An endpoint belongs to exactly one
artefact and is resolved by name via the transport.

Endpoints carry no protocol-type information.  The binder knows what
protocols speak between two endpoints; mismatched binds surface as
runtime failures when the receiver's id filter rejects an unexpected
carrier.  See [05-abi-conventions.md](05-abi-conventions.md) §Endpoint.

### Transport

A **transport** hosts channels and joins endpoints to them.  Its two
irreducible primitives are:

- **`channel`** — create or find a named channel on the transport (the
  unit of connection; a channel may be point-to-point or multipoint).
- **`attach`** — join a local endpoint to a channel in a **role**.  As an
  `INITIATOR` it installs the outbound callback (`local->send` /
  `local->send_ctx`) on the local endpoint (the `connect()` analog);
  thereafter `local->send(local->send_ctx, carrier)` delivers into the
  channel with no further addressing.  As a `TARGET` it installs the
  endpoint as the channel's receive sink (the `bind()`/`accept()` analog).

There is no `transport->send` — delivery on an attached channel is the
installed callback, not a transport call.  `send_to(ch, carrier)` is the
one-shot alternative: deliver to a channel without installing a standing
attach, for occasional traffic such as lifecycle pings.

A transport is itself a loadable plugin (`dlopen` / `dlsym` against
`fss_transport_create` / `fss_transport_destroy`) so that in-process,
SHM, and network transports are interchangeable by configuration.  See
[05-abi-conventions.md](05-abi-conventions.md) §Transport.

**In-process transport.** The identity wiring (`local->send =
peer->receive; local->send_ctx = peer->self`) leaves the transport
entirely off the per-send hot path.  Live-form carriers (carrying
`core::TypeId`) are valid here; a matched peer may take the zero-copy
fast path (cast `data_ptr` to the live object) on id equality.  See
[02-encodings.md](02-encodings.md) §`core::TypeId`.

**Wire transports (SHM, zenoh).** A wire transport that encounters a
`core::TypeId` atom (or any `fss:local-ptr` field) MUST drop it,
inline the pointed-to bytes, and re-hash the reduced meta to obtain
the flat carrier id before transmitting.  Only flat bytes cross the
boundary; the receiver never casts a serialised carrier as a live
object.  See `docs/design/shm-transport.md` and
`docs/design/zenoh-transport.md`.

Bind semantics and the relationship between transport primitives and
simulation phasing are detailed in `docs/design/binding-and-phases.md`.

### Artefact

An **artefact** is a loadable, deployable simulation component — a
`.so` / `.dylib` / `.dll` — that exposes one or more named endpoints.
It is created by the transport via `open(name)` and exports three
well-known C symbols: `fss_create`, `fss_get_endpoint`,
`fss_destroy`.  The artefact owns its endpoints; they are resolved by
name (via `fss_get_endpoint`) in the bind window — after construction
but before the `sim::event{Started}` carrier that closes the window.

An artefact wraps a **model** (see below) and optionally provides
standard control ports (`fss/sim`, `fss/config`, `fss/time`) on the
model's behalf.  The artefact does not choose its transport; the
transport loaded it.  See [05-abi-conventions.md](05-abi-conventions.md)
§Artefact and §Standard ports.

### Model

A **model** is the actual simulation component — a SystemC module, an
FMI FMU, a Python or Rust model — that an artefact wraps.  The model
sees only its own language API; FSS is the artefact's concern.  A
model is not an FSS object and has no FSS ABI.

### Binding

A **binding** (under `reference/languages/<lang>/`) is the per-language glue
that turns a model into an artefact.  It is responsible for:

- Constructing the model and registering its endpoints.
- Translating between the language's native carrier representation
  (e.g. a `tlm_generic_payload` in SystemC-TLM) and the FSS flat
  carrier.
- Providing the standard control ports (`fss/sim`, `fss/config`,
  `fss/time`) so the model does not need to implement lifecycle,
  configuration, or time-sync explicitly.

A binding is not a spec-normative object — its interface to the model
is language-defined.  It is normative only at the carrier boundary it
presents to the transport.

## Roles: node and orchestrator

The six kinds above are *things*; a running federation also has two
**roles** — how those things are deployed and driven.

- A **node** is a live instance of an artefact in the topology,
  addressable by the `<node-path>` portion of a locator (see Locators
  below).  An artefact is the deployable unit on disk; a node is its
  instantiation.  The reference ABI's opaque per-instance handle is
  `fss_node_t`.
- An **orchestrator** is the host role that creates the transport(s),
  loads artefacts as nodes, resolves and `bind`s their endpoints into a
  topology, and drives lifecycle (`fss/sim`) and configuration
  (`fss/config`).  It is the **sole configurator**: there is one
  orchestrator `fss/config` endpoint that every node pulls from (see
  Fan-in below).  "Orchestrator" is a role, not an object kind — any
  process that drives binds and lifecycle is acting as one (the
  reference orchestrator is the data-driven engine `reference/runtime/orchestrator/engine.c`
  (`fss_orchestrate`), invoked via `reference/examples/platforms/can_bus/matrix_host.c`;
  `platform_host.c` remains only as the untouched reference oracle the agent
  matrix is checked against).

## Fan-in and fan-out

A `bind` wires one local endpoint to one named peer.  Two
multiplicities build on that primitive:

- **Fan-in** (many → one): several source endpoints, each over its own
  transport instance, deliver into one target endpoint's `receive`.  The
  single outbound `send` slot lives on each *source*, so it never
  constrains the shared target — fan-in needs no special support and
  works today across heterogeneous transports.  The config pull (every
  node queries the one orchestrator `fss/config` responder) and the
  readiness latch are fan-in.
- **Fan-out** (one → many): one source endpoint delivers to several
  targets.  This is a **declared capability, not yet implemented**: an
  endpoint has a single `send` slot and a second `bind` overwrites the
  first.  The intended design is an append-only leg-list on the endpoint
  with an all-legs send.

**RULE (normative): fan-out MUST NOT carry a write-back protocol** — one
whose carrier has a `mutable_by:'target'` atom (e.g. `bus::Status`,
`config::Status`, `sim::Status`).  Each receiver would stamp its result
into a distinct copy and there would be no single carrier to return.
Write-back protocols are therefore round-trip (and MAY fan *in*), never
broadcast; only one-way protocols (a CAN frame, a pure sim broadcast)
may fan out.  A bind-time safety rail that rejects a fan-out bind of a
write-back protocol is future work, tied to atom-driven directionality.

## Composition

```
     ┌──────────── artefact (.so) ─────────────┐
     │  binding glue                            │
     │    ┌─────── model ───────────┐           │
     │    │  (SystemC / FMI / …)   │           │
     │    └────────────────────────┘           │
     │  endpoint A       endpoint B             │
     └─────────┬─────────────────┬─────────────┘
               │                 │
           bind │             bind │
               │                 │
         transport                transport
               │                 │
               carrier ─────────▶
```

The transport calls `open` to load the artefact, resolves endpoints
via `get_endpoint`, and calls `bind` to wire them together.  Carriers
flow between bound endpoints along installed callbacks; the transport
is off the hot path for in-process binds.

## Locators

An endpoint is named by a **locator** — a slash-separated hierarchical
path (`<node-path>/<endpoint-name>`), compatible with zenoh key
expressions.  The locator never names the transport: endpoints do not
choose transports; cross-transport routing is configured topology.  The
`fss/` path segment is reserved; model authors MUST NOT use it.

## Cross-references

- Carrier data model — [01-carrier.md](01-carrier.md).
- Field types and `core::TypeId` — [02-encodings.md](02-encodings.md).
- Atom registry — [03-atoms.md](03-atoms.md).
- Protocol compositions and `core::Extensions` — [04-protocols.md](04-protocols.md).
- Transport, endpoint, artefact ABIs (informative) — [05-abi-conventions.md](05-abi-conventions.md).
- Bind semantics and simulation phasing — `docs/design/binding-and-phases.md`.
- SHM transport design — `docs/design/shm-transport.md`.
- Zenoh transport design — `docs/design/zenoh-transport.md`.
