# Zenoh as an FSS transport binding

How FSS bags travel over Zenoh.  None of this is in the standard;
each transport invents its own answer.

## The whole thing in one paragraph

A bag-stream is a Zenoh key.  Each bag is a CBOR-encoded `fss-bag`
published or queried on that key.  Discovery is one well-known
key per node carrying a manifest bag.  Short-ID negotiation is an
optional efficiency layer.  That's everything.

## Naming

```
fss/<node>/<stream-name>
```

`<node>` is the locally-unique node identifier from
`fss-community:basics/identity.name`.  `<stream-name>` is whatever the node
chooses — typically the well-known purpose qname with `/` replaced
by `-`, but Zenoh allows the qname directly:

```
fss/cpu0/tlm-bus               ; conventional shortened form
fss/cpu0/fss-community:tlm-fields-bus   ; full qname form
```

The convention is up to the binding's implementers.

## Send / receive primitives

| FSS pattern              | Zenoh primitive                    |
|--------------------------|------------------------------------|
| One-way bag delivery     | `publish` / `subscribe`            |
| RPC (request → response) | `query` / `queryable`              |
| Discovery / scouting     | wildcard `subscribe` on `fss/*/manifest` |

A bag-stream's nature (one-way vs RPC) is declared in the manifest.

## Discovery

On startup:

```
1. publish  fss/<me>/manifest   payload = CBOR(my-manifest-bag)
2. for each bag-stream I open:
       declare a queryable or subscribe at fss/<me>/<stream>
3. subscribe fss/*/manifest      to learn about peers
```

The manifest bag follows the convention in
`../spec/04-conventions.md` §discovery — `fss-community:basics/identity` plus
one `fss-community:discovery/stream` per bag-stream the node opens.

On shutdown, publish a final empty bag at the manifest key so peers
notice the departure.

## Wire format

The payload of every Zenoh sample, query, or reply is the **CBOR
encoding of an `fss-bag`**.  No additional framing.

The same CBOR bytes that flow over Zenoh would be byte-for-byte
identical if the bag travelled over any other CBOR-friendly
transport.  This is the property the standard's CBOR-mandate buys.

## Short-ID negotiation

Optional but recommended for high-rate streams.

At the start of a session (after both peers have read each other's
manifests), they exchange a `negotiation` bag:

```
fss/<me>/<stream>/_negotiate    →    publishing this bag is the offer
```

The negotiation bag is a sub-bag (`encoding = "sub-bag"`) of fields
each of which is:

```cddl
; qname: "fss-community:zenoh-binding/short-id-binding"
fss-zenoh-binding-short-id-binding = {
    qname:     tstr,
    version:   tstr,
    encoding:  tstr,
    short-id:  uint .size 4,
}
```

After the negotiation bag is acknowledged (peer replies with the
same), subsequent bags on the stream MAY use the `short-id` field
in `fss-bag-field` and omit `qname`, `version`, `encoding`.

If a sender uses a short-id the receiver doesn't know, the receiver
returns an error bag and the sender re-sends with full strings.

## Time

`fss-community:basics/time-window` over Zenoh is just a one-way bag publication
on a `time-sync` stream.  An orchestrator publishes window updates
at `fss/<peer>/time-sync`; each peer subscribes.

`fss-community:basics/time` queries (current peer time) are RPCs at
`fss/<peer>/time-sync/current`.

## Lifecycle

Each lifecycle command is a query at
`fss/<peer>/lifecycle` carrying a bag with one
`fss-community:lifecycle/initialise` (or start, stop, finalise)
field.  The reply is a bag carrying
`fss-community:lifecycle/result`.

## TLM bus

`fss/cpu0/tlm-bus` is the initiator's *output* stream; equivalently
`fss/mem0/tlm-bus` is the target's *input* stream.  An RPC pattern
maps cleanly: the initiator queries the target's tlm-bus key with
the request bag; the target's queryable replies with a response bag.

For high-throughput, two paths:

1. **Zenoh shared-memory transport.**  When both ends are
   co-located, Zenoh can carry payloads via shared memory.  The
   bag descriptor referencing a SHM handle is the encoding; the
   binding rewrites to ptr+len locally.
2. **Pipelined / batched.**  The initiator publishes a batch bag
   containing many transaction sub-bags; the target replies with a
   batch of response sub-bags.  Latency-amortised at the cost of
   ordering complexity.

These are tactics inside the Zenoh binding.  No schema change.

## What this binding adds vs what it inherits

| Layer                           | Source                  |
|---------------------------------|-------------------------|
| `fss-bag` shape                 | FSS standard            |
| All descriptors (basics, TLM, …)| Community packages      |
| CBOR encoding                   | FSS standard            |
| Zenoh key naming                | Zenoh binding (this doc)|
| RPC vs pub/sub mapping          | Zenoh binding           |
| Manifest publication            | Zenoh binding           |
| Short-ID negotiation            | Zenoh binding           |
| SHM payload escape              | Zenoh binding           |

Roughly half the lines of code are FSS-standard work; half are
Zenoh-specific.

## Comparison with FMI / in-process / shared-memory bindings

The binding to FMI 3.0 puts the same CBOR `fss-bag` bytes in an FMI
`Binary` variable.  Discovery happens via `modelDescription.xml`.
RPC pattern is FMI's per-step Get/Set.  Same bag, different transport.

The in-process plugin binding (qbox-style) skips serialisation
entirely — the bag is a C struct passed by pointer; descriptors
identify which struct.  Same conceptual model, cheapest possible
transport.

The shared-memory binding uses Apache Arrow C Data Interface for
columnar payloads referenced from inside bag fields.  Same bag,
zero-copy hot path.

The bag mechanism is the only thing that doesn't change between
these bindings.
