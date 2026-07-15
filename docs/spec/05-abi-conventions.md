# 05 — ABI conventions

This section is **informative**.  The carrier mechanism (see
[01-carrier.md](01-carrier.md)), field types (see
[02-encodings.md](02-encodings.md)), atoms (see [03-atoms.md](03-atoms.md)),
and protocol identity (see [04-protocols.md](04-protocols.md)) are
the normative parts of FSS.  How a particular language binding or
transport implementation exposes them is convention.

The conventions documented here are the FSS reference C ABI
(`abi/`), shared by the in-process transport, the
SystemC binding, and the load_probe demo.  A pure-Rust FSS stack
would be free to define its own equivalents.

## Endpoint

An **endpoint** is a carrier sink (inbound `receive`) and, once bound, a
carrier source (outbound `send`).  Inbound and outbound are symmetric — the
same callback signature — and installed by opposite owners: the **artefact**
installs `receive`; the **transport** installs `send`/`send_ctx` at bind.
Reference C shape:

```c
/* both inbound (receive) and outbound (send); returns a status (FSS_SEND_*) */
typedef int (*fss_carrier_fn)(void *self, fss_carrier_t *carrier);

typedef struct fss_endpoint {
    void           *self;       /* inbound context (artefact-defined)        */
    fss_carrier_fn  receive;    /* inbound delivery; installed by artefact   */
    fss_carrier_fn  send;       /* outbound delivery; installed by bind; NULL = unbound */
    void           *send_ctx;   /* outbound context; transport-private       */
} fss_endpoint_t;
```

A model NEVER reaches into another endpoint; it delivers on a bound endpoint
by invoking the transport-installed callback — `ep->send(ep->send_ctx,
carrier)` — which returns exactly what the peer's `receive` returned (the
transport ferries the status back).  This one-liner is the whole delivery
operation; a language binding may wrap it in a convenience, but the ABI is
just the struct (no helper in the normative headers).  In-process 1:1 bind
is the identity `local->send = peer->receive; local->send_ctx = peer->self`
— no shim, no transport on the per-send path.

Endpoints carry no protocol-type information.  The binder is
responsible for knowing what protocols speak between two endpoints;
mismatched binds surface as runtime failures (the receiver's
carrier-id filter rejects the unexpected carrier).

The single `send`/`send_ctx` slot is what makes **fan-in** free and
**fan-out** unbuilt: many sources (each with its own slot, over its own
transport instance) deliver into one `receive`, but one source cannot
yet drive many targets — a second `bind` overwrites the first.  See
[00-object-model.md](00-object-model.md) §Fan-in and fan-out for the
capability and the normative no-fan-out-of-write-back rule.

## Transport

A **transport** resolves endpoints and establishes channels between them.
Its two irreducible jobs — `get_endpoint` (resolve a local handle) and
`bind` (establish a channel) — both *make* the channel a carrier rides, so
neither can itself be a carrier.  There is no `transport->send`: delivery on
a bound channel is the installed callback (`ep->send(...)`), not a transport
call.  Reference C shape (vtable):

```c
typedef struct fss_transport {
    void *self;
    fss_node_t     *(*open)        (void *self, const char *name);
    void            (*close)       (void *self, fss_node_t *node);
    fss_endpoint_t *(*get_endpoint)(void *self, fss_node_t *node, const char *endpoint_name);
    int             (*bind)        (void *self, fss_endpoint_t *local,
                                    const char *peer_locator);
    void            (*set_sink)    (void *self, fss_endpoint_t *local);  /* inbound dual of bind */
    int             (*send_to)     (void *self, const char *peer_locator,
                                    fss_carrier_t *carrier);
} fss_transport_t;
```

`bind(local, peer_locator)` resolves the peer locator ONCE and installs the
outbound channel on `local` (`local->send` / `local->send_ctx`); the peer is
named at bind-time, never per-send.  Thereafter the model delivers with
`local->send(local->send_ctx, carrier)`.  `send_to(peer_locator, carrier)` is
a **one-shot**: resolve + deliver without installing a standing channel
(nothing bound, nothing to mutate) — for occasional point-to-point traffic
such as lifecycle control pings.  `set_sink(local)` is the **inbound dual of
`bind`**: where `bind` installs the outbound channel from a locator *string*,
`set_sink` adopts an already-constructed *local endpoint* (a live pointer, in
general built on a different transport) as this transport's receive sink, which
no locator can name.  A cross-process transport (shm, zenoh) MUST implement it;
the in-process transport leaves it NULL, since its `bind` wires `receive`
directly.  Return codes:

```c
enum {
    FSS_SEND_OK          = 0,
    FSS_SEND_UNBOUND     = 1,   /* no bound channel, or locator unresolved */
    FSS_SEND_NO_RECEIVER = 2,   /* resolved peer has null receive          */
    /* future: FSS_SEND_QUEUE_FULL, FSS_SEND_DISCONNECTED, ... */
};
```

POSIX-shaped: `0` is success, non-zero is a reason.  Carriers are
atomic messages — byte-count semantics from `send(2)` do not apply
(the relevant POSIX analog is `mq_send(3)`).

A transport is itself a loadable **plugin**.  The host links no
transport: it `dlopen`s a transport `.so`/`.dylib` chosen at deploy
time and resolves two well-known factory symbols, then uses only the
vtable above — so swapping in-process for a wire transport is a config
change, not a recompile.

```c
fss_transport_t *fss_transport_create (const char *config); /* config: transport-defined, may be NULL */
void             fss_transport_destroy(fss_transport_t *transport);
const char      *fss_transport_name   (void);               /* short, stable, lowercase; no path/extension */
```

A plugin MUST also export a third factory symbol, `fss_transport_name()`,
which returns the transport's short, stable, lowercase name (e.g. `"shm"`,
`"zenoh"`), with no path or file extension.  This is the name a host uses to
select the plugin: a name→plugin loader maps `<name>` to the plugin file
`libfss_<name>.<ext>`, `dlopen`s it, and confirms it loaded the intended
transport by matching the plugin's exported `fss_transport_name()` against
the requested name.

**What is standard here, and what is not.**  The factory symbol names and the
vtable (struct layout + member names + return codes) ARE normative: an agent
`dlopen`s a transport it was never compiled against and drives it through the
vtable alone.  The integrator-assigned node and endpoint *names* that cross the
vtable (`open`, `get_endpoint`) are likewise standard concepts.  What is NOT yet
standardised is the **locator/config-string grammar**: the `config` passed to
`fss_transport_create` and the `peer_locator` passed to `bind` are transport-
defined opaque strings (e.g. `"create-rr:<name>"` for shm, `"key=<k>;<role>=<rv>"`
for zenoh).  A caller must therefore know a given transport's private dialect.
The intended direction (see the paper's *transport selection* open problem) is to
promote the structural selectors that must cross the ABI (transport identity,
endpoint, peer, role) to standard **atoms**, keeping a free-form transport-defined
tail (JSON in the reference) for medium-specific setup no peer should interpret.
The breadcrumb (below) already has this shape: a standard `transport` selector
plus an opaque `config`.

Artefacts are in turn instantiated *by* the transport via `open(name)` —
the **universal create path**: every transport `dlopen`s + `fss_create`s
the artefact, differing only in *where* (the host's process for
in-process, the receiver's process for shm, the remote host for zenoh)
and whether a process is forked first.  The locator is
`"<node>=<path>[@<inbound-endpoint>]"`; the optional `@<ep>` names the
inbound endpoint to wire as the transport's receive sink (the "connect"
half of open — so a receiver hosts its model with a single `open`).  A
cross-process transport may also accept a bare name (no `=`) and have the
receive side wired via the vtable's `set_sink` slot instead: this is the
form the agent runtime uses, since a co-hosted receiver constructs its
model on its own in-process transport and then adopts that live endpoint
onto the channel transport — a live pointer no locator can express, and
the reason `set_sink` is a first-class vtable verb rather than a
per-transport symbol.  Both transports and artefacts are thus `dlopen`
plugins against this header-only ABI; the host links neither.

## Artefact

For the family of transports that load an artefact via `dlopen` +
`dlsym` (in-process today; future FMI-binary, WASM, ...), the
artefact `.dylib`/`.so`/`.dll` exports three C symbols:

```c
fss_node_t     *fss_create      (fss_transport_t *transport, const char *name);
void            fss_destroy     (fss_node_t *handle);
fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name);
```

`fss_create` instantiates the artefact and returns an opaque handle;
`fss_get_endpoint` resolves a named endpoint on the handle (names
are local to the artefact's namespace; the transport prepends any
hierarchical prefixes); `fss_destroy` tears it down.

This convention only applies to binary-loader transports.  An out-of-
process transport (e.g. the zenoh transport, `transports/zenoh/`) instead
runs the artefact as a separate process that talks the transport's wire
protocol; no entry-point ABI is involved.

## Multi-artefact libraries (forward compatibility)

The reference convention is one artefact type per `.dylib` (singleton
symbols).  A future spec revision MAY define an optional
`fss_artefact_manifest()` entry point that exposes multiple types
from one library; loaders SHOULD prefer it when present and fall
back to `fss_create` otherwise.

## Standard ports and lifecycle

The FSS path segment `fss/` is reserved: model authors MUST NOT use an
`fss` segment in their endpoint names.  The binding provides standard
control ports under this prefix on behalf of every artefact node.

Two endpoint kinds:

- **Data endpoints** — model-provided, model-named (e.g. `"socket"`,
  `"can_rx"`); carry domain carriers.
- **Standard control ports** — binding-provided, FSS-named.  Advertised
  by presence: `get_endpoint` returns `NULL` for an unsupported port.

**Each standard port is bound to exactly one base protocol** — the port name
*is* the protocol selector, and the port accepts only that protocol's carrier.
This is the normative rule for the reserved namespace: `fss/<name>` ⇒ the
`<name>` base protocol.  Control of an artefact (lifecycle, configuration, time)
is therefore ordinary carrier delivery to a named endpoint — never a side
channel, a constructor argument, or an out-of-band hook.

Defined standard ports:

| Port path       | Base protocol / carrier | MUST / MAY |
|-----------------|-------------------------|------------|
| `<node>/fss/sim`    | sim — `sim::event`           | MUST       |
| `<node>/fss/config` | config — `config::param_request` | MAY    |
| `<node>/fss/time`   | time/sync — `time::window`   | MAY        |

`fss/time` carries the time-synchronisation protocol: a node sends its peer a
`time::window` `(Lower, Upper)` at a `Unit` resolution ("run at least to
`Lower`, do not pass `Upper`") and the peer answers with its own window.  The
exchange is symmetric and one-way (fire-and-forget — no request/grant pair); a
node that does no time-sync omits the port.  See
`core_protocols/time-sync/`.  A federation-wide coordinator barrier (HLA-style
TAR/TAG) remains design-pending.

Lifecycle is a **protocol, not an ABI verb**.  A peer delivers `sim::event`
carriers (`sim::EventCode`: Started, Stopped, …) to a node's `fss/sim` port,
either by BIND-THEN-SEND (bind a local endpoint to the port, then `ep->send(...)`)
or — for an occasional one-shot, the common case for lifecycle — by
`send_to("…/fss/sim", carrier)` with no standing channel.  There is
no `fss_start` ABI entry; the binding's `fss/sim` handler drives the kernel
(`sc_start` / `sc_stop`).

Configuration is likewise a protocol: a `config::param_request` carrier
Set/Gets a model's named parameters.  A node's own `fss/config` port answers
requests pushed *to* it.  In the reference orchestration the flow is inverted to
a **pull**: pushing config to N nodes from one orchestrator endpoint would need
fan-out of a write-back protocol (forbidden — `config::Status` is
`mutable_by:'target'`; see [00-object-model.md](00-object-model.md) §Fan-in and
fan-out), so instead each node, in its **bind window** (after construction,
before the `sim::event{Started}` that elaborates the model), issues a
`config::param_request{Get}` to the single orchestrator `fss/config` responder
and applies the reply pre-elaboration.  Many nodes querying one responder is
fan-in.  This is the standard, in-band replacement for any binding-specific
"configure" hook, a constructor argument, or an environment side-channel.  (The
reference SystemC binding maps `config::ParamName`/`ParamValue` onto the model's
CCI parameters by name.)

`get_endpoint` and `bind` are the two irreducible primitives: they
establish the channel a carrier travels over and therefore cannot
themselves be carriers.  Everything else is a carrier over an
established channel.

## Bootstrap injection — the standard breadcrumb

An agent that is brought into being by a launcher (fork / `exec`) or loaded
into a process needs to know which transport to use for the control channel
back to the orchestrator, and what configuration to pass to that transport's
`create()`.  This is the **breadcrumb**: a flat JSON object that carries
exactly those two facts:

```json
{"transport":"<name>","config":"<transport create() config string>"}
```

`transport` is a transport **name** (`fss_transport_name()`, e.g. `"shm"`), not a
plugin path: the agent resolves it to a plugin file (`libfss_<name>.<ext>` on its
transport-plugin search directory) and confirms the loaded plugin by matching its
`fss_transport_name()` — the *same* name-to-plugin resolution a data edge uses for
`control::Transport`, so the control bootstrap and data selection share one code
path and no path ever crosses the breadcrumb.  The agent is otherwise
medium-agnostic: it calls the plugin's `create(config)` and does not interpret
`config`, which is the transport's own create-config string (e.g.
`"create-rr:ctrl_chan_0"` for an shm transport, or whatever the transport's
`create()` contract specifies).

**Two standard delivery paths:**

- **CLI** (`--fss-parent '<json>'`): the launcher passes the breadcrumb as a
  command-line argument to a forked/exec'd agent.  The agent reads it from
  `argv` on startup.
- **In-process** (`fss_topology_transport_init`): when a model is loaded via
  `dlopen` into an embedding process, it calls this standard entry point after
  reading its native configuration:

```c
/* runtime/agent-core/include/fss/runtime/agent_core.h */
int fss_topology_transport_init(fss_agent_t *A, const char *breadcrumb_json);
```

Both paths result in the agent holding an initialised control transport,
ready to phone home.  Choosing a different control transport (e.g. zenoh
instead of shm for a networked launch) is a change to those two JSON strings;
no recompile is required.

The breadcrumb is an **opaque string** from the agent's point of view: the
agent loads the plugin and passes the config verbatim.  Per-data-edge transport
selection is now standardised as a carried **name**: an OP_SERVER / OP_CLIENT
`control::instr` names the edge's transport via its `control::Transport` field
(see §Topology control below), which the agent resolves to a plugin and loads
lazily.  What REMAINS future work is finer-grained per-*interface* selection, a
transport's right to refuse an edge, and the locator/config-string grammar (the
opaque `config` and `peer_locator` dialects).

## Topology control — the `control::instr` carrier

The orchestrator drives an agent through a standard, self-describing carrier:
**`control::instr`** (`core_protocols/control/instr.jsonnet`), generated as
`FSS_CONTROL_ID` / `FSS_CONTROL_META` by `tools/fss_compile.py`.

`control::instr` is a **round-trip** carrier: `control::Status` is
`mutable_by:'target'` (the agent writes its result back in-place, the same
reply pattern as `config::Status` in the config pull).  An independently
built agent can therefore receive it by Path A (known id, compiled against
`FSS_CONTROL_ID`) or Path B (meta-resolve from `FSS_CONTROL_META`).

`control::instr` is an ordinary described carrier, chosen, documented, and
consumed exactly like the others (`atoms/control/`, same form as config/sim/time).
What sets it apart is its **role, not its form**: every other carrier is *carried
by* the fabric, whereas `control::instr` is *used by* it, to wire itself into
being.  A topology transport must understand this one carrier to function at all,
which makes it foundational rather than merely carried.

The control carrier is delivered to the agent's **control endpoint**, which
is NOT a reserved `fss/<name>` port; it is the endpoint the agent registers
on the transport it loaded from the breadcrumb.

The operation set (Construct, Server, Client, Bind, Arm, Stop, Done) is the
standard `control::OpCode` encoding, so any conforming agent speaks it.  A
`control::instr` also carries a `control::Transport` field: an OP_SERVER /
OP_CLIENT instruction names the data-edge transport by that carried name (the
value returned by the transport plugin's `fss_transport_name()`, e.g. `"shm"`,
`"zenoh"`), rather than by any coarse shm-vs-zenoh flag.  The agent resolves
that name to a plugin file `libfss_<name>.<ext>` on its transport-plugin search
directory and `dlopen`s it lazily on first use, confirming the loaded plugin by
matching its exported `fss_transport_name()` against the requested name.
Adding a transport is therefore "drop a plugin on the search path and name it",
with no agent recompile.  What stays the orchestrator runtime's own affair, and
is **non-normative**, is only the *plan*: which instructions it issues, and in
what order, to realise a particular topology.

When the control channel rides the SHM transport (the reference bootstrap medium
for a local fork), `control::instr` crosses SHM slots like any other carrier, so
it must fit the transport's slot cap (`SLOT_DATA_CAP`).  That cap is a property of
the SHM transport, not of `control::instr`: the reference sizes it to 512 bytes so
the 288-byte `control::instr` fits with room to spare.  Growing the control carrier
therefore touches the SHM slot only because control *uses* SHM; it does not couple
to any data protocol.  A wider control payload is handled by choosing a control
transport whose slot fits it (widen the shm segment config, or name zenoh in the
breadcrumb), without a recompile.

## Consuming a carrier's fields

A receiver MUST identify a carrier before consuming it.  It does so by
one of two strategies:

- **Known id (Path A).**  The receiver recognises `carrier->id` as a
  protocol it was built against, so it already knows every field's
  offset.  It treats `data_ptr` as that layout and accesses fields
  directly — a single integer compare, then fixed-offset reads/writes,
  no meta parsing.  Example: the SystemC binding casts `data_ptr`
  directly to a live `tlm_generic_payload` when `carrier->id ==
  FSS_TLM_ID`.

- **Resolve by meta (Path B).**  A receiver that does not recognise
  `carrier->id` MUST NOT dispatch the carrier at guessed offsets.  It
  MUST instead resolve the needed fields by qname from the carrier meta
  (`qname → byte_offset`), and SHOULD cache the result keyed by
  `(id, qname)` so subsequent access is a lookup, not a re-parse.  This
  resolver is protocol-independent: one piece of library code per
  language, not per protocol.

The governing rule is **identify-or-reject**: a receiver that can neither
recognise the `id` (Path A) nor resolve the required fields from a meta
(Path B) MUST reject the carrier — never reinterpret unknown bytes at
guessed offsets.  Path A is a permitted optimisation (MAY); Path B is the
mandatory interoperability floor — every conforming consumer MUST support it.

The meta MAY be absent (`meta_ptr == NULL`, `meta_size == 0`) when the
transport guarantees both ends already share the layout for that `id` —
for example a transport that sends the meta once, caches it on both sides
keyed by `id`, then ships only `id` + data thereafter (the in-process and
SHM transports rely on this; a wire transport such as zenoh can negotiate
it).  Such a carrier is consumed by Path A.  This caching is a transport
concern; the standard neither mandates nor describes the negotiation — it
only requires that a carrier reaching a receiver be either id-recognisable
or meta-resolvable, else rejected.

## C-side mirrors

The reference headers are:

- `abi/include/fss/carrier.h` — carrier struct.
- `abi/include/fss/endpoint.h` — endpoint type.
- `abi/include/fss/transport_abi.h` — transport vtable.
- `abi/include/fss/artefact_abi.h` — artefact entry points.
