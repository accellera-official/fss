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

A **transport** connects endpoints and moves carriers between them.  Its
two irreducible primitives are:

- **`get_endpoint`** — resolve a local handle by name.  The `socket()`
  analog: allocates the thing carriers are delivered *to*.
- **`bind`** — establish a channel from a local endpoint to a named
  peer, resolving the peer locator **once**.  The `connect()` analog:
  installs the outbound callback (`local->send` / `local->send_ctx`) on
  the local endpoint.  Thereafter `local->send(local->send_ctx, carrier)`
  delivers to the bound peer with no further addressing.

There is no `transport->send` — delivery on a bound channel is the
installed callback, not a transport call.  `send_to(peer_locator,
carrier)` is the one-shot alternative: resolve + deliver without
installing a standing channel, for occasional point-to-point traffic
such as lifecycle pings.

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
standard control ports (`fss/sim`, `fss/config`) on the model's
behalf.  The artefact does not choose its transport; the transport
loaded it.  See [05-abi-conventions.md](05-abi-conventions.md)
§Artefact and §Standard ports.

### Model

A **model** is the actual simulation component — a SystemC module, an
FMI FMU, a Python or Rust model — that an artefact wraps.  The model
sees only its own language API; FSS is the artefact's concern.  A
model is not an FSS object and has no FSS ABI.

### Binding

A **binding** (under `languages/<lang>/`) is the per-language glue
that turns a model into an artefact.  It is responsible for:

- Constructing the model and registering its endpoints.
- Translating between the language's native carrier representation
  (e.g. a `tlm_generic_payload` in SystemC-TLM) and the FSS flat
  carrier.
- Providing the standard control ports (`fss/sim`, `fss/config`) so
  the model does not need to implement lifecycle or configuration
  explicitly.

A binding is not a spec-normative object — its interface to the model
is language-defined.  It is normative only at the carrier boundary it
presents to the transport.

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
