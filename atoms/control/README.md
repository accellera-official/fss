# control:: — Topology-control atoms

The vocabulary in which an orchestrator states a binding to an agent:
which node to construct, which channel to serve or attach, when to arm,
when to tear down.  These atoms compose the [`control::instr`](../../core_protocols/control/instr.jsonnet)
carrier (see [`core_protocols/control/`](../../core_protocols/control/)).

`control::` atoms are declared, versioned, and carried exactly like any
other atom.  What sets the protocol apart is its **role, not its form**:
every other carrier is *carried by* the fabric, whereas `control::instr`
is *used by* it, to wire itself into being — a topology transport must
understand this one carrier to function.  It is therefore foundational,
though mechanically an ordinary described carrier.

## Catalogue

| Atom                    | Version | wire           | byte_size | mutable_by | read_by   | phase    | Description                                                                                                    |
|-------------------------|---------|----------------|-----------|------------|-----------|----------|----------------------------------------------------------------------------------------------------------------|
| [`control::OpCode`](OpCode.libsonnet)     | 1     | `uint .size 4` | 4        | initiator  | target    | request  | Operation.  `Ping=0`, `Construct=1`, `Server=2`, `Client=3`, `Arm=4`, `Bind=5`, `Stop=6`, `Done=9`.            |
| [`control::Status`](Status.libsonnet)     | 1     | `uint .size 4` | 4        | target     | initiator | response | Result of interpreting the instruction, written by the agent.  `Ok=0`; non-zero = op-specific failure.         |
| [`control::Roundtrip`](Roundtrip.libsonnet) | 1   | `uint .size 4` | 4        | initiator  | target    | request  | Server/Client: 1 if the DATA channel being stood up is itself round-trip (create-rr/attach-rr), 0 for one-way. |
| [`control::Flags`](Flags.libsonnet)       | 1     | `uint .size 4` | 4        | initiator  | target    | request  | Per-op bitmask: `COUNT=1` (wrap sink with the frame oracle), `OPTIONAL=2` (skip if ep absent). (The transport is now named in `control::Transport`, not a flag bit.) |
| [`control::Node`](Node.libsonnet)         | 1     | `tstr`         | variable  | initiator  | target    | request  | Target node, or `node/endpoint`, the op acts on.                                                               |
| [`control::Locator`](Locator.libsonnet)   | 1     | `tstr`         | variable  | initiator  | target    | request  | Op-dependent locator: model locator (Construct), channel name (Server/Client), peer `node/endpoint` (Bind).    |
| [`control::PeerEp`](PeerEp.libsonnet)     | 1     | `tstr`         | variable  | initiator  | target    | request  | Client: the peer endpoint name (the bind locator's endpoint half).                                             |
| [`control::Transport`](Transport.libsonnet) | 1   | `tstr`         | variable  | initiator  | target    | request  | Server/Client: the NAME of the transport carrying this data edge (`fss_transport_name()`); the agent resolves it to a plugin and loads it lazily. Empty = the agent's default channel transport. |

Per-field mutability, role, and phase are intrinsic to each atom.
`control::Status` is `mutable_by:'target'`, so the composition is a
round-trip carrier (the return path is derived, not configured).

## Notes

- **The operation set is standard, the plan is not.**  `control::OpCode`
  is the standard vocabulary an agent speaks; which instructions an
  orchestrator issues, and in what order (the *plan*), is the runtime's
  own non-normative affair.
- **`control::Node`/`Locator`/`PeerEp`/`Transport` are inline `tstr` in v0.1**
  (fixed byte_size slots in the composition); the strings the reference
  runtime passes (node names, DLL paths, channel names, transport names) fit
  those slots.
- **The transport is selected by NAME, not a flag bit.**  `control::Transport`
  carries `fss_transport_name()` (`"shm"`, `"zenoh"`, …); the agent resolves it
  to `libfss_<name>.<ext>` on its transport-plugin search dir, loads it lazily on
  first use, and confirms the loaded plugin by matching `fss_transport_name()`.
  Adding a transport is a new plugin on the path, no agent recompile — the coarse
  shm-vs-zenoh flag of earlier drafts is gone.
