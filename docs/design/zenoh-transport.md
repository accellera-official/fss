# Zenoh transport

**Status:** built (v0.1).  `reference/transports/zenoh/`, gated on `FSS_FETCH_ZENOH=ON`
(CPM-fetches `eclipse-zenoh/zenoh-c` 1.9.0; target `zenohc::lib`).

Where the SHM transport is the same-machine fast path (`shm-transport.md`),
zenoh is the **network / cross-host** path.  Both move only atom *bytes* across
the boundary; neither dlopens artefacts (that is an in-proc concern).

## Two carrier-flow shapes, two zenoh primitives

FSS carriers split cleanly by whether the receiver writes anything back:

| flow | zenoh primitive | use for | config |
|---|---|---|---|
| **request/reply** (default) | `z_get` → `z_queryable` → `z_query_reply` | MUTABLE carriers — a `txn` whose `Status` / read-data is written back | `key=…` |
| **pub/sub** (one-way) | `z_put` → `z_subscriber` | IMMUTABLE / fan-out carriers — `can::frame`, a `sim::event` broadcast | `key=…;pubsub` |

This is the user's framing: *pub/sub for carriers with no mutable fields and/or
multi-connected endpoints; request/reply for the rest.*  Request/reply is the
default because it is the one that honours the **return-path contract**
(`transport_abi.h`): a bound `send()` is synchronous and two-way — it returns
the peer receive's status, and on return the carrier's data region reflects the
peer's in-place mutation.  Pub/sub `send()` is fire-and-forget and returns
`FSS_SEND_OK` with no write-back — valid only for carriers with no written-back
field.

## Mapping onto the FSS vtable

- **`fss_transport_create(config)`** — `z_open` a session.  `config` is a
  `;`-separated option string:
  - `key=<prefix>` — this node's key-expression prefix (`<node>/<endpoint>`,
    zenoh-key-compatible per `binding-and-phases.md`).
  - `mode=<peer|client>` — zenoh session mode (default peer).
  - `pubsub` — select the one-way shape (default is request/reply).
  - `listen=<endpoint>` / `connect=<endpoint>` — explicit zenoh endpoints
    (e.g. `tcp/127.0.0.1:7789`).  Giving one disables multicast scouting, so
    two same-host peers rendezvous deterministically over that endpoint rather
    than relying on multicast discovery (which is often blocked/slow on a dev
    box — see "Discovery" below).
- **`open(name)`** — the universal "instantiate + connect a node here" verb:
  `name` is `"<node>=<path>[@<inbound-endpoint>]"`.  The transport `dlopen`s +
  `fss_create`s the artefact **on this (the remote) host** and, if `@<ep>` is
  given, wires that endpoint as the receive sink (declaring the
  queryable/subscriber — see `set_sink`); returns the real node so
  `get_endpoint` can resolve its other endpoints.  Only flat bytes cross the
  session; the model runs in this process.  A bare name (no `=`) is the legacy
  sentinel form (host wires the sink via the vtable's `set_sink` slot).
- **`bind(local, peer_key)`** — install `local->send`: the `z_get` request/reply
  fn (default) or the `z_put` publish fn (pubsub).  `peer_key` is the peer's
  key expression.
- **`send_to(peer_key, c)`** — one-shot of the same.
- **`set_sink(transport, sink)`** — normative transport vtable slot (the
  inbound dual of `bind`): declares the receive side on this node's `key`
  prefix — a `z_queryable` (request/reply) whose handler delivers to the sink
  then replies with the mutated bytes + status, or a `z_subscriber` (pubsub)
  whose handler just delivers.  `open(...@<ep>)` calls this internally; a host
  calls it directly for a bare sink or a peer that can't be `dlopen`'d.  The
  vtable slot replaces the earlier per-transport exported symbol
  (`fss_zenoh_set_sink`) that a driver had to resolve by name.

## Wire framing

The carrier byte format is the only cross-ABI contract (`carrier.h`); both peers
agree on this framing:

```
request payload = [carrier_id : u64 LE][data bytes …]
reply   payload = [status     : i32 LE][data bytes …]
```

The queryable handler decodes `[id][data]`, hands the sink a flat
`fss_carrier_t` aliasing a local copy of the data (valid for the receive call),
lets the sink mutate it in place, then replies `[status][mutated data]`.  The
`z_get` side blocks on a capacity-1 fifo reply channel, then copies the reply's
data back over the caller's carrier and returns the status.

## Discovery

Two separate processes each `z_open` their own session and must find each other.
Default zenoh peer discovery is UDP multicast scouting, which on a typical dev
machine is slow or blocked — measured: two default-config loopback peers did not
connect within ~2 s.  So the transport accepts explicit `listen=`/`connect=`
endpoints and disables multicast when one is given; the receiver listens, the
sender connects, and they rendezvous immediately.  The federation tests use a
loopback TCP endpoint for exactly this.

## TLM over the wire (built)

A real SystemC-TLM `b_transport` crosses the boundary over zenoh, proven by the
`fss_tlm_over_wire` federation test (a host writes then reads a SystemC memory
artefact's RAM; the read returns the written bytes with an Ok status).  This
needs more than the round-trip: a TLM carrier is a **pointer-carrier** — its
`data_ptr` points to a separate payload of `bus::Length` bytes (and
`byte_enable_ptr` to another) — so the pointer is meaningless to the peer.

The fix is the **generic carrier serializer** (`reference/languages/core-c`,
`fss/c/wire.h`), driven entirely by the carrier meta:

1. **Serialize** (transport send): walk the meta; for each `fss:local-ptr`
   field, read its length from the `attrs.length_at` companion field and inline
   the pointed-to bytes.  See `fss_carrier_serialize`.
2. **Deserialize** (transport receive): rebuild the flat region and repoint each
   pointer field at the inlined bytes laid into a scratch arena
   (`fss_carrier_deserialize`).  The SystemC receiver's existing foreign/flat
   path then reads `bus::Data` as a (now valid, local) pointer and runs
   `b_transport`.
3. **Write-back** (transport reply): the receiver re-serializes the mutated
   carrier; the sender overlays scalars (Status) and copies read data back into
   its own payload buffer in place (`fss_carrier_apply_reply`).

This is protocol-INDEPENDENT — one piece of code, every pointer-carrier — and it
lives in `core-c` (`fss/c/wire.h` + `fss/c/meta.h`), so the SHM transport gets the
same capability for free.  Before transmitting, the transport calls
`fss_meta_flatten`: it **drops the non-serialisable `core::TypeId` atom** (and
inlines the `fss:local-ptr` payloads) and **re-hashes the reduced meta** to derive
the **flat carrier id** (`0xa16da8f9ada715fe`), distinct from `FSS_TLM_ID`
(`0xb22e5166992195b9`, the live id).  The wire therefore carries the flat id and
the flat meta — never the live id — so the receiver's `id == FSS_TLM_ID` fast-path
gate is false and it never casts deserialised wire bytes as a live object.  This
id split is the whole mechanism; see `docs/spec/02-encodings.md` §core::TypeId and
§"In-process pointer inlining".

SC-initiator-over-wire works at the mechanism level today: a live
`tlm_generic_payload` serialises across the boundary (proven by the
`tlm_live_gp_serialize` test).  The remaining integration piece is a full
two-process federation test driving a real SC initiator artefact (task: the
SC-initiator-over-wire federation); the host-driven target direction (model as
target) already runs end to end over zenoh (`fss_tlm_over_wire`).

## Out of scope (v0.1)

- SC-model-as-initiator over the wire (the `initiator_stub` flat-form emit
  above); the target direction is built.
- Multi-peer / MPSC fan-in on a queryable; `z_querier`-cached sessions.
- The zenoh SHM feature (`Z_FEATURE_SHARED_MEMORY`, unstable) for same-host
  zero-copy — the lean SHM transport already covers the same-host fast path.
- Per-carrier auto mode-select from the meta `mutable_by`.
