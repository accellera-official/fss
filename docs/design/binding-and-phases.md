# Binding and phases

Design note for the bind mechanism and its relationship to simulation
phasing.  Grounded in `docs/papers/2024.tex` ("Simulation Phases").
Status: **approved in principle** (2026-06-01) — all decisions settled
(§Decisions); not yet in the normative spec.  Increment 1 implemented; a
later iteration this session pushed the ABI further (lifecycle and bind are
*both* protocols now, not ABI verbs — §Reference ABI surface), which
supersedes increment 1's `fss_start` (slated for increment 2 refactor).

## Problem

Three things the current design does not handle:

1. **Chicken-and-egg.** If bind is a protocol (a carrier exchange), A must
   send a bind-carrier to B — but the channel to B is what bind creates.
2. **Multi-socket.** A `multi_passthrough_*` socket takes N bindings, N =
   number of FSS peers, unknown until binds are declared.  Sockets cannot
   be added after `end_of_elaboration`, so adapter lanes must be built
   *as each bind arrives*, inside the artefact, on its kernel thread.
3. **Atomic create+start.** Today the SystemC artefact constructs `top`
   and runs `sc_start(SC_ZERO_TIME)` inside `fss_create`
   (`languages/systemc/include/fss/systemc/artefact.h`).  Elaboration is
   over before `get_endpoint` returns, so there is no window to bind in.

## The three relationships

Bind is well-founded only if exactly one connection is *given*, not
negotiated.  That connection is the endpoint's link to its own transport.

| Relationship            | How established                | When                     |
|-------------------------|--------------------------------|--------------------------|
| endpoint ↔ local transport | **primordial** (by construction) | birth — never negotiated |
| transport ↔ transport      | **configured** (deployment wiring) | launch — not model logic |
| endpoint ↔ peer endpoint   | **negotiated** (bind protocol over the above) | bind window |

- **Primordial.** An endpoint is *created by* its transport (in-proc:
  `dlopen` + `fss_create`; Zenoh: it joins a session).  There is always a
  local transport and the endpoint is always already attached.  This is
  the channel the bind protocol's first hop rides — it needs no prior
  bind, which is what dissolves the chicken-and-egg.
- **Configured.** Transport↔transport topology is a deployment concern
  (the in-proc transport sees everything it loaded; a Zenoh transport
  joins a session).  Endpoints never negotiate it.  This is the one place
  a configured topology legitimately exists; keeping it out of model logic
  keeps the endpoint ABI minimal.
- **Negotiated.** The peer relationship is the *outcome* of the bind
  protocol, carried over the primordial + configured channels.  It MAY
  resolve to a direct channel (transport drops out of the data path).

The 2024.tex loader/router/memory example *is* this model: the loader does
not find the memory — the **router orchestrates the local bind**.  "Who
can cause A to be bound?" → A's local transport.

## Phase vs State

2024.tex distinguishes **Phase** (state of a single homogeneous simulator)
from **State** (the heterogeneous federated whole).  Binding lives in both,
and the boundary is load-bearing:

- **Intra-simulator (Phase).** A SystemC kernel imposes a *global*
  `end_of_elaboration` barrier per simcontext; `sc_start` is all-or-
  nothing.  So all of *this* simulator's FSS lanes MUST bind before *this*
  simulator's elaboration closes.  This is the kernel-forced **mechanism**
  (the phase split: park before `sc_start`, close the window on demand) —
  but its *trigger* is still a carrier (a `sim::event{Started}` to the
  `fss/sim` port), not an ABI verb.  Crossing the barrier is expressed in
  the protocol; only the act of crossing it lives in the binding.
- **Inter-simulator (State).** Fully local and negotiated, per 2024.tex:
  each simulator only needs *its own* connections bound; the federation
  advances collaboratively (Demand / Request / Accept / Refuse).  No
  global "system is bound" barrier.  Modelled with `sim::` carriers, not
  ABI.

A is "bound" when all of *A's* declared connections are bound — a local
predicate, not a global one.

## Bind as protocol

Bind is a carrier exchange, not an artefact ABI verb — **with one
irreducible floor.**  You cannot carrier-ify the act of *obtaining the
handle a carrier is delivered to*: at `fss_create` time there is no
`receive` to aim at.  So `fss_get_endpoint(node, name)` stays — it is the
bootstrap that hands the transport the primordial-channel handle; only
then can a bind-carrier flow.

*Endpoint vs lane.* The artefact **declares its endpoints (named ports)
at construction**, so `get_endpoint` resolves them in the bind window even
with **zero lanes** behind them.  A **lane** (the actual SystemC socket /
`multi_passthrough_*` sub-binding) is built **per bind-carrier** — which
is how N peers are discovered as binds arrive, not pre-declared.

1. The host/launcher binds A to B by **sending a bind-carrier to B's
   locator** — there is no `bind` ABI verb.  Delivery uses the
   locator-addressed `send` (transport resolves the locator over the
   configured topology + name resolution); the peer relationship is
   *protocol state* each side records, not transport-level wiring.  So the
   artefact boundary is pure carriers, and so is the transport's control
   surface.
2. The bind-carrier announces A's carrier-id(s) + capabilities.  B
   replies (a second carrier).  This is **discovery**.
3. Each side does *real local work* on receipt: the SystemC side
   constructs and binds its adapter lane **on the kernel thread**
   (marshalled via the existing cross-thread dispatch queue — endpoints
   have simcontext affinity, so the host thread cannot build the socket).
4. **Path selection falls out of discovery.** If A's send-id ==
   B's receive-id and the transport permits (same process), they agree —
   *once, at bind time* — to use the direct path:
   - in-proc SystemC↔SystemC: send the live `tlm_generic_payload*` and
     cast on receipt (**Path 1**); FSS marshalling drops out.
   - mismatched ids / cross-process: stay on the transport-relayed FSS
     carrier path (**Path 3/4**).
   This moves the Path-1-vs-3/4 decision from per-send to per-bind (a
   sender-side win) and makes "FSS is signalling, then gets out of the
   way" concrete.

Net: FSS is a **discovery/negotiation layer** (ICE/STUN-shaped), not
necessarily a steady-state data path.

## Reference ABI surface (minimized)

The guiding rule: **the ABI is only what cannot be a carrier.** Everything
else — bind, lifecycle, config, time — is a carrier to a port.  Two
irreducible primitives remain at the transport, one floor at the artefact:

**Transport ABI** — `open` / `close` / `get_endpoint` / `send`:
- `send(endpoint, carrier)` is **locator-addressed**: the carrier names its
  destination; the transport resolves it over the configured topology + name
  resolution.  No pre-set peer pointer required.
- **No `bind` verb, no `start` verb** — both removed.  The only irreducible
  transport jobs are *resolve a local handle* (`get_endpoint`) and *deliver
  a carrier to a locator* (`send`).

**Artefact ABI** — `fss_create` / `fss_get_endpoint` / `fss_destroy`:
- `fss_create` constructs and **parks in the bind window** (no `sc_start`).
  No mid-elaboration pause, so **no psystemc dependency**.
- `fss_get_endpoint(node, name)` is the **irreducible floor** — it yields
  the handle carriers target, which cannot itself be a carrier.
- **No `fss_start`** — closing the bind window is triggered by a
  `sim::event{Started}` carrier to the `fss/sim` port (§Standard ports).

`fss_endpoint_t { self, receive, … }` keeps `receive` as the delivery
primitive; the `peer` field becomes recorded protocol state (locator
resolution cache), not transport wiring.

## Standard ports

Two kinds of endpoint:
- **Data endpoints** — *model-provided*, *model-named* (`socket`, `can_rx`);
  carry domain carriers (TLM, CAN).  Bind-carriers target these.
- **Standard control ports** — *binding-provided*, *FSS-named*; carry FSS
  protocol carriers.  The model does not implement them; the language
  binding does (its handler drives the kernel).

Naming: a **reserved `fss/` segment** under the node.  Model authors MUST
NOT use an `fss` segment.  Defined ports:

| Port | Carrier | Required | Role |
|------|---------|----------|------|
| `<node>/fss/sim`    | `sim::event` (`sim::EventCode`)   | **MUST** | lifecycle + time: `Bound → Elaborated → Started → Paused/Resumed → Stopped`, `AdvanceTime`, `EventBoundary`.  Replaces `fss_start`: the `fss/sim` handler runs `sc_start`/`sc_stop`. |
| `<node>/fss/config` | `config::param_request`           | MAY      | parameter get/set.  Advertised *by presence*: `get_endpoint(".../fss/config")` returning null ⇒ unsupported. |

Time is **folded into `fss/sim`** (the `sim::EventCode` vocabulary already
unifies phase and time events).  Split it out only if time-grant traffic
demands its own channel.

## Collaborative state protocol (federation level)

The `fss/sim` port is where 2024.tex's collaborative phasing lives — it can
Accept / Refuse / Demand a transition, not just obey:
- `sim::EventCode`: `Bound, Elaborated, Started, Paused, Resumed, Stopped,
  AdvanceTime, EventBoundary`; `sim::Status { Ok, Failed }`; `sim::Time`.

A simulator drives its own `Bound → Elaborated → Started` locally (the
phase-split mechanism, triggered by an `fss/sim` carrier).  Across
simulators, the same carriers negotiate State: a component
asserts/accepts/refuses an event; the federation advances only when every
*connected* peer agrees.  The multi-message choreography (ordering,
time-grant negotiation, async responses) is open issue #7 and stays
deferred — this note settles the bind-time + lifecycle-trigger model.

## Decisions

- **[DECIDED] Bind is a reserved carrier**, delivered via `receive` (not
  a dedicated `fss_bind` entry).  Chosen for expandability: control
  operations we forget today (discovery, capability, phase, time-grant)
  can be added as carriers tomorrow with no ABI change, and every
  transport gets them for free.  Floor: `fss_get_endpoint` stays (the
  handle a bind-carrier targets cannot itself be a carrier).
- **[DECIDED] Two separable properties, split:**
  - *(a) Identify-or-reject (safety) = MUST.*  A receiver MUST identify a
    carrier — by `id`, or by resolving its meta by qname — before
    consuming it, and MUST reject what it can neither recognise nor
    resolve (no reinterpreting unknown bytes at guessed offsets).  **This
    resolves open issue #2.**
  - *(b) Direct-path short-circuit (performance) = MAY.*  The bind-time
    negotiation where matched same-process peers bypass FSS marshalling
    (in-proc SystemC↔SystemC → Path 1) is a permitted optimisation.  The
    carrier (meta-resolve) path is the mandatory interoperability floor.
  Rationale: mandate the interop floor + the safety rule; leave
  performance permitted.  Mandating an optimisation raises the conformance
  bar without improving interop and would be unspecifiable portably
  ("direct" differs per language: GP cast / Rust call / …).
- **[DECIDED] Locator = transport-relative hierarchical name.**  A
  slash-separated path (`<node-path>/<endpoint>`), Zenoh-key-compatible,
  embeddable in a federation namespace.  **No transport scheme** — the
  locator never names *how* to reach the peer (consistent with "endpoints
  don't choose transports"; cross-transport routing is configured
  topology).  Direction set; exact grammar finalised when the first
  cross-transport federation forces the detail (today only in-proc, where
  the locator is effectively dylib + endpoint name).
- **[DECIDED] Lifecycle is a protocol, not ABI verbs.**  `start`/`stop`/
  `pause`/… are `sim::event` carriers to the `fss/sim` port, not C verbs.
  `fss_start` (increment 1) is therefore superseded.  The kernel mechanism
  (deferred `sc_start`, bind window) survives; only the *trigger* moves
  from a verb to a carrier.  Consistent extension of bind-as-protocol.
- **[DECIDED] `bind` eliminated as a transport verb.**  `send` is
  locator-addressed; bind is purely a carrier to a peer locator; the peer
  relationship is recorded protocol state.  Transport ABI = `open` /
  `close` / `get_endpoint` / `send`.
- **[DECIDED] Standard ports** (§Standard ports): reserved `fss/` segment;
  `fss/sim` (lifecycle+time) = MUST, `fss/config` = MAY (advertised by
  presence — null `get_endpoint` ⇒ unsupported).  Two endpoint kinds:
  model-provided data endpoints vs binding-provided control ports.

## Implementation staging

**Increment 1 — DONE (2026-06-01), ctest 9/9 green.**  `fss::bind`
carrier id `0xa77eea52894cb077` (after core::Extensions rename + slot added); phase split + bind-as-carrier landed;
`sc_find_object` in the bind window confirmed valid pre-elaboration.
*(install the architecture; single-socket; tests stay green):*
- Phase split: `fss_create` stops running `sc_start`; add `fss_start`
  (artefact ABI + `transport.start` vtable + inproc plumbing + the
  `extern "C"` export wrapper each artefact emits).  Kernel thread parks
  in the bind window after constructing `top`; `fss_start` closes it.
- `get_endpoint` must resolve in the bind window (pre-`end_of_elaboration`)
  — `sc_find_object` over the constructed hierarchy.  **Verify** (the one
  real risk).
- Bind-as-carrier: define a minimal `fss::bind` control carrier (real
  composition + generated id `FSS_BIND_ID`, following the `tlm` pattern).
  `transport.bind` keeps its internal peer-routing wiring **and** delivers
  a bind-carrier to each side's `receive`; `endpoint_receive` recognises
  `FSS_BIND_ID` and returns (no dispatch).  Mechanism only — the carrier's
  discovery payload is unused until increment 2.
- Probe flow becomes `open → get_endpoint → bind → start → send`.

**Increment 1.5 — DONE (2026-06-01), ctest 9/9 green.**  ABI minimized:
- Removed `fss_start` (artefact ABI) + `transport.start`/`transport.bind`
  (vtable).  Transport ABI = `open`/`close`/`get_endpoint`/`send`;
  `send` is now `send(self, const char *dest, carrier)` (locator-addressed,
  resolved via inproc's `unordered_map` name→endpoint registry filled by
  `get_endpoint`).  `FSS_SEND_UNBOUND` → `FSS_SEND_NO_DEST`.
- `fss/sim` standard port: binding-provided; `get_endpoint("fss/sim")`
  returns a control endpoint whose `sim_receive` runs `start()` on
  `Started(2)` / `signal_stop()` on `Stopped(5)`.  `fss/config` is
  advertised by presence (no special code — unknown `fss/` name → null).
  FSS_SIM header generated (id `0x2b40a044b78453c3`).
- `load_probe` flow: `open → get_endpoint("socket"|"fss/sim") → bind-carrier
  to "socket" → Started to "fss/sim" → sends → Stopped`.
- *Follow-ups (not breakage):* `docs/spec/05-abi-conventions.md` and the
  Rust/Python runtime mirrors still name the old verbs / `FSS_SEND_UNBOUND`
  — fold into the spec-promotion pass.

**Increment 2 (deferred):** per-bind SystemC **lane** construction on the
kernel thread (multi-socket); initiator-side artefact wrapping;
SystemC→SystemC federation; discovery-driven Path-1 selection at bind
(fill the bind-carrier's announced-id payload).

## Non-goals (this note)

- Late joiners / mid-elaboration binding (needs the psystemc pause; this
  note is pre-`sc_start` only).
- Full sim-lifecycle choreography beyond bind (open issue #7).
- Time-grant negotiation (HLA TAR/TAG-style).
