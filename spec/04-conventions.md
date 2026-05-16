# FSS Specification — Conventions

This document is **non-normative** but strongly recommended.  It
describes patterns that emerge naturally from the bag mechanism and
that the FSS community expects to reuse across implementations.

## Bag-streams

A **bag-stream** is a transport-specific channel over which bags
flow.  The bag mechanism does not formalise streams; transports do.
Examples:

- A Zenoh key expression (`fss/cpu0/tlm-bus`) is a bag-stream.
- An in-process function pointer that takes an `fss-bag` is a
  bag-stream.
- An FMI 3.0 binary variable carrying a serialised bag is a
  bag-stream.

A node typically opens several bag-streams, one per logical
"interface" it implements.  Stream naming is a transport concern.

## Discovery

A node SHOULD publish a **manifest bag** when it joins the
federation.  The manifest bag is a bag carried over a transport-defined
discovery channel (e.g. Zenoh `fss/<node>/manifest`, broadcast on join).

A manifest bag SHOULD contain at least:

- A field describing the node — by convention,
  `qname = "fss-community:basics/identity"` (from the community
  basics package).
- One or more fields advertising the bag-streams the node opens.

The descriptor for a stream advertisement is conventional, not
normative.  A reasonable shape (CDDL):

```cddl
; A community-owned descriptor, outside the fss:* reserved namespace.
;
; qname: "fss-community:discovery/stream"
fss-community-discovery-stream = {
    purpose:        tstr,            ; well-known purpose qname,
                                     ; e.g. "fss-tlm:bus" or "fss-control:command"
    transport-name: tstr,            ; transport-specific name,
                                     ; e.g. a Zenoh key, an FMI variable name,
                                     ; an in-process callback handle
    direction:      "in" / "out" / "bidirectional",
    ? descriptors:  [* {qname: tstr, version: tstr}],
                                     ; descriptors expected to appear
                                     ; in bags on this stream
}
```

The standard does not mandate any particular discovery descriptor;
this is a recommendation, not a requirement.

## Lifecycle

Lifecycle is a convention over the bag mechanism, not a separate
interface.  A node SHOULD open a `lifecycle` bag-stream and accept
bags whose fields carry well-known lifecycle qnames:

- `qname = "fss-community:lifecycle/initialise"` — request to
  transition from `created` to `initialised`.
- `qname = "fss-community:lifecycle/start"` — `initialised` →
  `running`.
- `qname = "fss-community:lifecycle/stop"` — `running` → `stopped`.
- `qname = "fss-community:lifecycle/finalise"` — `stopped` →
  `finalised`.

Each request is a bag containing one such field (with empty payload,
or with implementation-specific configuration data); the response is
a bag containing a `"fss-community:basics/status"` field (or any
other status descriptor the deployment chooses).

The lifecycle qnames live in a community package, not the standard's
reserved namespace.  Implementations are free to use a different
lifecycle convention; the bag mechanism imposes none.

## TLM bus (worked example)

A TLM-style memory-bus interaction is a bag-stream where each bag
carries fields drawn from a TLM-fields descriptor package.

A request bag for a write transaction might contain:

| `qname`                              | `bytes` (decoded)                              |
|--------------------------------------|------------------------------------------------|
| `fss-community:tlm-fields/address`   | `{ space: "system", offset: 0x1000 }`          |
| `fss-community:tlm-fields/size`      | `{ bytes: 4 }`                                 |
| `fss-community:tlm-fields/direction` | `"write"`                                      |
| `fss-community:tlm-fields/payload`   | `[0xDE, 0xAD, 0xBE, 0xEF]`                     |
| `fss-community:basics/time`          | `{ seconds: 0.0, step: 0 }`                    |

The corresponding response bag contains a `fss-community:basics/status`
and optionally a `payload` (for read-back) and a
`fss-community:basics/time` for completion-time.

A node that wants to attach AXI cache attributes adds:

| `qname`                                  | `bytes` (decoded)                                   |
|------------------------------------------|-----------------------------------------------------|
| `fss-community:axi-extra/cache-attr`     | `{ bufferable: true, modifiable: true, ... }`       |

Receivers that don't understand AXI cache attributes pass them
through unchanged.

## Configuration

Configuration is just a bag.  A node may publish a configuration bag
on a `config` stream where each field's `qname` identifies a
configuration knob.  Typed knobs use typed descriptors; untyped knobs
use a generic `key/value` descriptor.

Suggested convention:

```cddl
; qname: "fss-community:config/scalar"
; A typed scalar configuration value.
fss-community-config-scalar = {
    key:   tstr,
    value: any,                ; CDDL "any" — accept any CBOR value
}
```

## Events

A typed event is a bag with a single field (or a few) carrying the
event's payload.  The qname identifies the event type.  Multiple
events in flight = multiple bags on the events stream.

## Control / inspect

Same pattern.  Control commands and inspection reads/writes are
bags with appropriate qnames.

## Why these are NOT in the standard

Because once you have the bag mechanism, "lifecycle", "discovery",
"TLM bus", "config", "events", "control" all collapse to the same
shape.  Promoting any of them into the standard adds normative
content without adding capability.  Better to let them stabilise as
community packages, where they can evolve faster than the standard.
