# Discovery and connection

How peers find each other and establish a usable channel.

## What's standard, what's transport-specific

| Concern                         | In the standard?     | Where defined                     |
|---------------------------------|----------------------|-----------------------------------|
| Manifest *content*              | Yes (as convention)  | `spec/04-conventions.md` §discovery |
| Stream-naming convention        | Yes (as convention)  | `spec/04-conventions.md` §bag-streams |
| Manifest *delivery* mechanism   | **No**               | Per-transport binding             |
| Connection establishment        | **No**               | Per-transport binding             |
| Short-ID negotiation            | **No**               | Per-transport binding             |
| Liveness / heartbeats           | **No**               | Per-transport binding             |
| Authentication                  | **No**               | Per-transport binding             |

The standard provides a uniform message *content* and *naming convention*
— enough that two peers, once they're talking, agree about what's
flowing.  It deliberately says nothing about how they start talking,
because the answer is fundamentally different per transport.

## The qbox "dance" simplified

qbox had six typed bind methods (`bindEventsIf`, `bindBusIf`,
`bindTimeSyncIf`, `bindControlIf`, plus get-handle pairs) plus a
node-creation entry (`fssCreateNode`).  Connecting two nodes
required:

1. `fssCreateNode("a")` and `fssCreateNode("b")` to get bind handles.
2. For each interface type both sides exposed:
   - `a->bindEventsIf("eventsX", b->getEventsIfHandle("eventsX"))`
   - `b->bindEventsIf("eventsX", a->getEventsIfHandle("eventsX"))`
3. Repeat for `bindBusIf`, `bindTimeSyncIf`, `bindControlIf` …

Six typed dance steps × every interface name × both directions.

In the bag model there is one kind of channel — a bag-stream — so the
dance collapses:

1. Open both nodes.
2. Read each one's manifest.
3. For each pair of streams that should be connected, hand each side
   the other's stream handle (or whatever the transport calls it).

That's it.  No per-interface-type bind ceremony.  All the flexibility
that made qbox's bind methods six in number — different signatures
per interface type — is gone because every channel carries the same
type of payload (a bag).

## Per-transport patterns

### In-process plugin (qbox-style)

Discovery is "the host loaded my .so".  Connection is "the host wired
me to my peer".  The orchestrator code reads both nodes' manifests
and matches up streams by purpose.

A reasonable C ABI for an FSS in-process plugin:

```c
/* Provided by the plugin */
typedef struct fss_plugin_node fss_plugin_node_t;

fss_plugin_node_t *fss_plugin_create  (const char *name,
                                       const fss_bag_t *config);
const fss_bag_t   *fss_plugin_manifest(fss_plugin_node_t *n);
void               fss_plugin_destroy (fss_plugin_node_t *n);

/* For each stream the plugin exports: */
typedef int (*fss_plugin_stream_handler_t)(void *ctx,
                                           const fss_bag_t *in,
                                           fss_bag_t       *out);

int fss_plugin_open_stream(fss_plugin_node_t       *n,
                           const char              *stream_name,
                           fss_plugin_stream_handler_t *out_handler,
                           void                  **out_ctx);
```

The orchestrator pseudo-code:

```c
fss_plugin_node_t *cpu = fss_plugin_create("cpu0", NULL);
fss_plugin_node_t *mem = fss_plugin_create("mem0", NULL);

const fss_bag_t *mem_manifest = fss_plugin_manifest(mem);
/* find the stream with purpose = "fss-community:tlm-fields/bus" */
const char *mem_tlm_in = ...;

fss_plugin_stream_handler_t mem_tlm_handler;
void *mem_tlm_ctx;
fss_plugin_open_stream(mem, mem_tlm_in, &mem_tlm_handler, &mem_tlm_ctx);

/* tell cpu where to send TLM transactions */
fss_plugin_set_peer_handler(cpu, "tlm-out",
                            mem_tlm_handler, mem_tlm_ctx);
```

This is shorter than the qbox dance because there's only one channel
type.  An orchestrator can be ~20 lines.

### Zenoh

Self-discovery: nodes publish their manifest at
`fss/<name>/manifest`; everyone subscribes to `fss/*/manifest`.  No
orchestrator.

Connection is implicit — once a node knows a peer's name, it knows
the Zenoh keys for the peer's streams (`fss/<peer>/<stream>`), and
publishes / queries directly.

### FMI 3.0

Discovery via `modelDescription.xml` — the FMU's metadata enumerates
every Binary variable carrying an FSS bag-stream, plus its purpose.
The FMI importer reads the XML, presents the streams to the host,
and the host wires them up like the in-process case.

### Sockets / network

Discovery via configured endpoint URLs (or DNS-SD, or whatever the
deployment uses).  Once a peer's address is known, manifest fetch is
just a request to a well-known path on that address.

### Adapters

Two transports can be bridged by an adapter node that speaks both:
subscribes to bags on transport A, republishes on transport B.  This
is just a normal FSS node — no special standard feature needed.

## What the manifest must carry to make connection easy

Per `spec/04-conventions.md` plus practical experience:

- **Identity** — the node's locally-unique name (so peers can address it).
- **Per-stream record** — for each bag-stream the node opens:
  - `purpose`: a well-known qname classifying the stream (e.g.
    `fss-community:tlm-fields/bus`)
  - `transport-name`: the transport-specific endpoint name (Zenoh
    key, FMI variable name, in-process callback handle)
  - `direction`: in / out / bidirectional
  - `descriptors`: optional list of descriptor qnames likely to
    appear in bags on this stream
- **Capabilities / tags** — `real-time`, `deterministic`,
  `supports-short-id`, etc.

A manifest with this content is enough for any orchestrator (host
code, Zenoh peer, FMI importer, …) to wire two nodes together.

## What we're NOT solving

- **Authentication / authorisation.**  Per-transport.
- **Trust establishment.**  Per-transport.
- **Cross-transport interop without an adapter.**  We accept that
  bridging Zenoh and in-process plugin requires a small adapter
  node; we're not going to design a meta-transport that does it
  automatically.
- **Service discovery scaling.**  Wildcard manifest subscription
  works for tens of nodes; thousands need a registry.  Transport
  binding's problem.
