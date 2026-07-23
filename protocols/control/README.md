# control/ — topology-control protocol

The instruction an orchestrator sends an agent to realise a topology:
construct a node, serve or attach a channel, bind an in-process edge,
arm, stop, done.  This is the control language of the reference runtime
(`reference/runtime/`), carried as a standard FSS carrier.

`control::instr` is an ordinary described carrier, chosen and consumed
like the others.  What sets the protocol apart is its **role**: every
other carrier is *carried by* the fabric, whereas this one is *used by*
it, to wire itself into being.  A topology transport must understand
`control::instr` to function, which makes it foundational.  The
instruction *vocabulary* (`control::OpCode`) is standard; which
instructions a runtime issues, and in what order (the *plan*), is that
runtime's own non-normative affair.

## Canonical definition

The canonical protocol definition is [`instr.jsonnet`](instr.jsonnet).
The runtime C spelling of the instruction (the flat `fss_ctrl_instr`
struct, byte-compatible with the v0.1 inline composition) lives in
[`reference/runtime/control-protocol/`](../../runtime/control-protocol/).

## Atom composition

| Offset | Size | Atom                 |
|--------|------|----------------------|
| 0      | 4    | `control::OpCode`    |
| 4      | 4    | `control::Status`    |
| 8      | 4    | `control::Roundtrip` |
| 12     | 4    | `control::Flags`     |
| 16     | 64   | `control::Node`      |
| 80     | 128  | `control::Locator`   |
| 208    | 48   | `control::PeerEp`    |
| 256    | 32   | `control::Transport` |
| —      | —    | `core::Extensions` (sub-meta; no data bytes) |

Atom definitions: [`atoms/control/`](../../atoms/control/) and
[`atoms/core/`](../../atoms/core/).

Per-field mutability, role, and phase are intrinsic to each atom; see
the atom catalogue.  v0.1 keeps every field inline (fixed byte_size), so
the data region is byte-identical to the flat runtime struct.

The protocol id is the FNV-1a-64 of the canonical CBOR meta of this
composition, with the sub-meta exclusion rule applied
(see [docs/spec/01-carrier.md](../../docs/spec/01-carrier.md) §Identity).

## Sequence

```mermaid
sequenceDiagram
    participant Orchestrator as Initiator (orchestrator)
    participant Agent as Target (agent)

    Note over Orchestrator: build carrier:<br/>OpCode, Flags, Roundtrip,<br/>Node / Locator / PeerEp;<br/>Status undefined
    Orchestrator->>Agent: send carrier
    Note over Agent: interpret op against agent state<br/>(construct / server / client /<br/>bind / arm / stop / done);<br/>write Status
    Agent->>Orchestrator: same carrier (mutated)
    Note over Orchestrator: read Status
```

Single round-trip; `control::Status` is written on the return path.

## Status

- Atom composition: defined.
- Jsonnet composition: present (this directory).
- Runtime C spelling: [`reference/runtime/control-protocol/`](../../runtime/control-protocol/)
  (`fss_ctrl_instr`, byte-compatible with this composition).

## Design-pending

- **Per-endpoint selection & registration refusal** — the transport is now
  named per data edge (`control::Transport`, resolved to a plugin and loaded
  lazily by the agent), so selection is per-edge rather than a coarse
  shm-vs-zenoh bit.  What remains is richer per-*interface* binding (one node's
  endpoints split across transports) and a transport's right to *refuse* to
  carry an endpoint; see the paper's *Open problem: transport selection*.
- **Locator grammar** — `control::Locator` carries a transport-defined
  string (e.g. `"create-rr:<name>"`).  Promoting the structural
  selectors to standard atoms, with a free-form transport-defined tail,
  is future work.
