# txn:: — Transactional-interaction atoms

Atom family for the transactional pattern: **locator + operation +
payload + result**.  A request names a target, says what to do, may
carry data; the target acts and returns a status.

This is the general shape, not a single domain.  A memory-mapped
read/write (TLM, AXI, AHB) is the canonical instantiation — `Address64`
locates, `Command` says Read/Write, `Data`/`Length32` carry the payload,
`Status` returns the result.  The same atoms suit any addressed
load/store-shaped exchange.  Other transactional protocols (named-key
config, key-value stores) share the pattern but supply their own
operation and status vocabularies; see those namespaces.

## Catalogue

| Atom               | Version | wire                                                    | byte_size | mutable_by | read_by   | phase    | Description                                                                                        |
|--------------------|---------|---------------------------------------------|-----------|------------|-----------|----------|----------------------------------------------------------------------------------------------------|
| [`txn::Address64`](Address64.libsonnet)  | 1       | `uint .size 8`                                          | 8         | initiator  | target    | request  | Target physical address.  Up to 64 bits; consumers MUST validate range for narrower buses.         |
| [`txn::Command`](Command.libsonnet)      | 1       | `uint .size 4`                                          | 4         | initiator  | target    | request  | Operation code.  Allowed values: `Read = 0`, `Write = 1`.                                          |
| [`txn::Length32`](Length32.libsonnet)    | 1       | `uint .size 4`                                          | 4         | initiator  | target    | request  | Number of bytes in `txn::Data`.  Up to 4 GiB.                                                     |
| [`txn::Data`](Data.libsonnet)            | 1       | `bstr` (wire) / `fss:local-ptr` (in-process layout)    | variable  | either     | both      | both     | Payload bytes; size given by `txn::Length32`.                                                     |
| [`txn::Status`](Status.libsonnet)        | 1       | `uint .size 4`                                          | 4         | target     | initiator | response | Response code, written by target.  Allowed values: `Ok = 0`, `Fail = 1`.                           |

## Semantics

- `txn::Command::Read` (`= 0`): target fetches `txn::Length32` bytes
  starting at `txn::Address64` and writes them into `txn::Data`.
- `txn::Command::Write` (`= 1`): target stores the bytes from
  `txn::Data` at `txn::Address64`.
- Atomicity: at the atom level, atoms make no atomicity guarantee.
  Specific protocols (e.g., TLM) define atomicity over a full
  transaction.
- Endianness: all multi-byte scalar atoms are little-endian on the wire.

## Future atoms

Anticipated additions, defined when concrete consumers require them:

- `txn::Address32` — for 32-bit-only buses where `Address64` overstates.
- `txn::ByteEnableLength32` / `txn::ByteEnableData` — partial-strobe writes.
- `txn::StreamingWidth32` — streaming-mode bursts.
- `txn::Burst` — burst-length and burst-type for AXI-style protocols.
- `txn::Snoop` — coherency hints.

The right boundary between shared `txn::` atoms and protocol-specific
vocabularies (operation enums, status codes) will firm up as more
protocols are composed — specialise when a real protocol needs it,
not before.
