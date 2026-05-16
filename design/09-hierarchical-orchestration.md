# Hierarchical orchestration

How a federation actually gets built, top-down, using the bag mechanism.

## The problem

Something has to start the simulation, decide which nodes exist,
configure them, wire them up, drive lifecycle, and tear them down.
The qbox model handled this with host code calling typed bind methods
on each pair of nodes.  Under the bag mechanism we have one channel
type and no typed binders, so the problem reframes:

- How does a node get its initial configuration?
- How does it get told who its peers are?
- How does it learn that "your `out` port should be connected to
  peer X's `in` port"?
- How does this compose recursively when a node is itself a
  container?

This document proposes a pattern.  None of it is in the FSS standard;
all of it is a community convention on top of the bag mechanism.

## The pattern: an orchestrator is just another node

Every node in the federation has at most one **parent** — another
node that drives its orchestration.  The root has no parent; that's
the only thing distinguishing it.

The vocabulary is a small set of bag fields exchanged between a
parent and a child:

```
parent → child:  "your config source is <peer-ref>"
parent → child:  "spawn a sub-component named X of type Y"
parent → child:  "connect your local port P to peer Q's port R"
parent → child:  "disconnect P"
parent → child:  "transition to phase Z" (lifecycle)

child → parent:  "configuration request: key K"
child → parent:  "ack / nack last command"
child → parent:  "lifecycle status update"
```

These are all bag-shaped messages with qnames in a community package
(`fss-community:orchestration`).  See the proposed CDDL in
`../interface-examples/fss-orchestration.cddl`.

## Worked example

Build a federation with one model `f1` and one bus `b1`, with
`f1.out` connected to `b1.in`.

### Root setup (transport-agnostic)

The root has its own config file.  In it:

```toml
[node.f1]
type = "fss-plugin:libfoo.so"
config = { foo-rate = 100 }

[node.b1]
type = "fss-plugin:libbus.so"
config = { width = 64 }

[[connection]]
from = { node = "f1", port = "out" }
to   = { node = "b1", port = "in" }
```

Root reads this; nothing standard about how (its private business).

### Step 1 — spawn f1

Transport-specific (dlopen, exec, container start, …).  The spawn
mechanism delivers to `f1`:

- Its name (`"f1"`).
- A bag carrying initial bootstrap fields:
  - `fss-community:orchestration/parent` → peer-ref pointing at root
  - `fss-community:orchestration/config-source` → peer-ref (often the
    same as parent)

Concretely for an in-process plugin:

```c
fss_bag_t bootstrap = {0};
fss_orch_set_parent       (&bootstrap, &root_ref);
fss_orch_set_config_source(&bootstrap, &root_ref);
fss_plugin_node_t *f1 = fss_plugin_create("f1", &bootstrap);
```

For Zenoh: root publishes the bootstrap bag at `fss/f1/_bootstrap`
and the spawned process subscribes there before it does anything
else.

### Step 2 — f1 fetches its config

Now alive, `f1` knows root from the bootstrap.  It opens an
ordinary bag-stream to root's "config" stream (whose name root
advertised in the `config-source` peer-ref or in the bootstrap)
and exchanges bags using whatever config-descriptor package the
deployment uses.  For example, with a hypothetical
`fss-community:kv` package:

```
f1 → root (on the config stream):
    bag containing one field
      qname: "fss-community:kv/get"
      value: { key: "foo-rate" }

root → f1 (on the same stream):
    bag containing one field
      qname: "fss-community:kv/value"
      value: { key: "foo-rate", value: 100 }
```

The orchestration vocabulary is silent on what the config stream's
descriptors look like — that's a deployment / community choice.
Configuration, inspection, control surfaces, and any other
key-value-shaped interaction can use the same primitive.  This is
the same observation we made earlier: "config is just a bag".

### Step 3 — root spawns b1 the same way

### Step 4 — root tells f1 to wire up its out port

```
qname:  "fss-community:orchestration/connect-port"
fields:
   "fss-community:orchestration/local-port" → "out"
   "fss-community:orchestration/peer"       → peer-ref(b1)
   "fss-community:orchestration/peer-port"  → "in"
```

`f1` does whatever its transport requires:

- For Zenoh: starts publishing on the keyexpr `b1`'s manifest told
  it to use for the in-port.
- For in-process plugin: stores `b1`'s callback handle (received via
  the peer-ref).
- For sockets: opens a socket to `b1`'s endpoint.

`f1` acknowledges with `fss-community:orchestration/ack`.

### Step 5 — root drives lifecycle

```
parent → f1:  bag with "fss-community:lifecycle/initialise"
parent → b1:  bag with "fss-community:lifecycle/initialise"
... wait for both acks ...
parent → f1:  bag with "fss-community:lifecycle/start"
parent → b1:  bag with "fss-community:lifecycle/start"
... simulation runs ...
```

### Step 6 — teardown

Mirror image: `stop`, `disconnect-port`, `finalise`.

## Recursive composition

`f1` itself may be a container that needs to instantiate its own
sub-components.  When it does, it acts as the **parent** of those
sub-components, using the same orchestration vocabulary.  Its own
parent (the root) doesn't know or care.

This means the federation is a tree, not a flat list.  At each
level, the parent–child relationship is established by the spawn
bootstrap.  A sub-component knows its parent (via
`orchestration/parent`) but not its grand-parent — and doesn't need
to.

## Configuration scoping

When `f1` asks its config-source for a key, it asks for keys in its
local namespace.  The config-source (root, or `f1`'s own parent) is
responsible for translating to its private config representation.

The root's config file might be hierarchical:

```toml
[node.f1.foo-rate]
value = 100

[node.f1.subcomponents.s1.bar-width]
value = 8
```

When `f1`'s sub-component `s1` asks its config-source (which is `f1`)
for `bar-width`, `f1` translates upward:
`s1` needs `bar-width` → `f1` looks up `subcomponents.s1.bar-width`
locally → if not present, asks **its** parent (root) for
`f1.subcomponents.s1.bar-width`.

This is the same pattern as Linux's `/proc/<pid>/environ` or
GNU getconf — hierarchical key resolution with parent fallback.
The bag mechanism doesn't impose this; the convention does.

## What stays transport-uniform

- The vocabulary of orchestration commands (qnames) is
  cross-transport.
- Every command and every reply is a bag.
- A node only needs to handle bags on its parent-control stream and
  reply on its parent-back stream.

## What's transport-specific

- **Spawn mechanics.**  How a parent actually creates a child is
  fundamentally different per transport: dlopen, fork-exec,
  container start, kubernetes apply, FMI instantiate, …
- **Peer-ref encoding.**  A `peer-ref` carries a transport name
  ("zenoh", "in-proc", "fmi") and a transport-specific endpoint
  string.  Receivers handle the relevant transport(s).
- **Bootstrap delivery.**  How the very first bag — containing
  `parent` and `config-source` peer-refs — reaches a freshly-spawned
  node depends on transport.

Multi-transport federations (e.g. a Zenoh peer talking to an
in-process plugin pair) need an adapter at the boundary.  The
adapter is just a node that speaks two transports and translates
peer-refs between them.

## Per-transport bootstrap recipe

The single transport-specific concern is delivering the bootstrap
bag to a freshly-spawned child.  Each binding picks one of the
patterns below (or invents its own; these are conventions, not
mandates).

| Transport         | Spawn                      | Bootstrap delivery                              | `peer-ref.endpoint` encoding              |
|-------------------|----------------------------|-------------------------------------------------|-------------------------------------------|
| In-process plugin | dlopen + `fss_plugin_create(name, bootstrap_bag)` | bag passed directly as create() argument | opaque pointer / numeric handle ID        |
| Zenoh             | fork-exec or container start | parent publishes at `fss/<child>/_bootstrap` *before* spawn; child subscribes there as its first action | base keyexpr e.g. `fss/cpu0`              |
| FMI 3.0           | importer's `fmi3Instantiate*` | importer writes bootstrap CBOR into a designated `fmi3Binary` variable before `fmi3EnterInitializationMode` | FMU instance ID + variable-group name     |
| TCP / sockets     | fork-exec with parent endpoint as argv / env | child connects to parent and announces; parent sends bootstrap as first message | URL e.g. `tcp://host:1234/path`           |
| Kubernetes        | `kubectl apply` or operator | bootstrap CBOR mounted as a secret / configmap, plus parent endpoint via env | service URL e.g. `http://parent.ns.svc/`  |

The pattern is uniform in shape — every recipe ends with the child
holding a bag containing `fss-community:orchestration/parent` and
`fss-community:orchestration/config-source` peer-refs.  Only the
delivery channel differs.

## Bootstrap-bag minimum

What every parent SHOULD include when spawning a child:

| Field qname                                          | Required? | Purpose |
|------------------------------------------------------|-----------|---------|
| `fss-community:orchestration/parent`                 | yes       | Where to send acks, receive commands |
| `fss-community:orchestration/config-source`          | yes       | Where to fetch configuration (often the same as parent) |
| `fss-community:basics/identity`                      | recommended | Tells the child what name to call itself |
| `fss-community:orchestration/peer-ref` (self)        | optional  | The child's own peer-ref, if the parent has already minted one |
| Deployment-specific configuration sub-bag            | optional  | Initial config delivered eagerly to avoid a round-trip |

The first two are the core: with just those, a child can come up,
ack, and start asking for everything else.

## How this compares to existing systems

| System              | Orchestration model                                   |
|---------------------|-------------------------------------------------------|
| qbox `fss_*`        | Host code calls typed bind methods per-interface-type |
| FMI Master          | C API; importer drives lifecycle and variable wiring  |
| ROS 2 launch files  | XML/Python; declarative; rclcpp launchers spawn nodes |
| Kubernetes          | Operator + CRDs; declarative + reconciliation loop    |
| Erlang OTP          | Supervision tree; processes spawn and monitor children|

The bag-based pattern proposed here borrows from Erlang OTP's
supervision tree (recursive parent-child, parent dies → children
restart) and ROS 2 launch (declarative composition + spawn-and-wire),
but does both over the FSS bag mechanism.  Nothing new is invented.

## Why this isn't in the standard

Because once you have:

- The bag mechanism (in the standard)
- Transport bindings (per-transport)
- A small community-published vocabulary (`fss-community:orchestration`)

… orchestration falls out for free.  Any orchestrator (a custom
script, a launch tool, a long-running daemon) just sends bags using
the orchestration vocabulary; any node accepts them on its parent
stream.  The standard didn't have to grow.

## Open questions

1. **Should the orchestration vocabulary be the de-facto default?**
   Even though it's not normative, deployments will benefit from a
   canonical version.  A reference implementation that ships with
   `fss-gen` would help convergence.
2. **What canonical key-value descriptor for config?**  We've
   factored config out of orchestration into "just a bag stream",
   but every deployment will then invent its own kv descriptors.
   A community `fss-community:kv` package with `get` / `value` /
   `set` / `list` shapes would converge this.  Worth doing
   eventually; not strictly necessary for v0.1.
3. **Should `connect-port` be acknowledged before the orchestrator
   issues the next command?**  Probably yes for serial ordering;
   needs a deadline / timeout convention.
4. **What if a child's parent dies?**  Erlang's answer (children die
   too) is one option; another is "children become parentless,
   continue running".  Per-deployment policy.
5. **How does dynamic re-configuration work?**  An orchestrator
   sending `disconnect-port` + `connect-port` mid-simulation —
   should the standard / convention say anything about quiescing
   data flow during the swap?
