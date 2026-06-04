# tlm/ — TLM carrier shape

Read/write memory-mapped transactions over FSS.  Carrier shape for the
TLM-2.0 base protocol (IEEE 1666.1 §6); FSS packages the carrier without
owning the protocol design.

## Canonical definition

The canonical carrier definition is [`transaction.jsonnet`](transaction.jsonnet) plus the
sequence diagram in this README.  There is no hand-written C accessor: in
SystemC the carrier id is recognised and the live `tlm_generic_payload`
is used natively; other consumers resolve fields by qname from the carrier
meta at runtime.  `CMakeLists.txt` generates only the id + CBOR meta
(`fss/known_carriers/tlm_id.h`) from the composition.

## Atom composition

Faithful TLM-2.0 generic payload (all 10 attributes):

| Offset | Size | Atom                    |
|--------|------|-------------------------|
| 0      | 8    | `txn::Locator`          |
| 8      | 4    | `txn::Operation` (`Read=0, Write=1, Ignore=2`) |
| 12     | 4    | `txn::Length`           |
| 16     | 8    | `txn::Data` (local-ptr) |
| 24     | 4    | `txn::Status` (signed `tlm_response_status`) |
| 28     | 4    | `txn::StreamingWidth`   |
| 32     | 8    | `txn::ByteEnable` (local-ptr) |
| 40     | 4    | `txn::ByteEnableLength` |
| 44     | 1    | `txn::DmiAllowed`       |
| 48     | 4    | `tlm::GpOption` (inline; not a generic `txn::` atom) |
| —      | —    | `core::Extensions` (sub-meta; no data bytes) |

Per-field mutability, role, and phase are intrinsic to each atom; see [`atoms/`](../../atoms/) for the atom catalogue.

Atom definitions: [`atoms/txn/`](../../atoms/txn/) and
[`atoms/core/`](../../atoms/core/).

`txn::Data` uses layout `fss:local-ptr` in-process (declared in
`transaction.jsonnet` as a per-entry layout override; the atom's registry wire type
is `bstr`).
`core::Extensions` permits hops to wrap the carrier without changing
the carrier id; it is a sub-meta (nested meta over the one data
region; no data bytes of its own) (see
[docs/spec/04-protocols.md](../../docs/spec/04-protocols.md) §Extensions).

The carrier id is the FNV-1a-64 of the canonical CBOR meta of this
composition, with the sub-meta exclusion rule applied
(see [docs/spec/01-carrier.md](../../docs/spec/01-carrier.md) §Identity).

## Sequence

```mermaid
sequenceDiagram
    participant Initiator
    participant Target

    Note over Initiator: build carrier:<br/>fill Locator, Operation, Length,<br/>Data (if Write); leave Status undefined
    Initiator->>Target: send carrier
    Note over Target: read Locator, Operation, Length;<br/>execute the transaction;<br/>write Data (if Read), write Status
    Target->>Initiator: same carrier (mutated)
    Note over Initiator: read Status; read Data (if Read)
```

Single round-trip; mutable fields are written on the return path.
No queueing at the carrier level — queueing is the implementation's
concern (e.g., the SystemC artefact wrapper queues and dispatches
on the kernel thread).
