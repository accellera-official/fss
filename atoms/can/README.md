# can:: — Classic CAN frame atoms

Atom family for classic CAN frames, faithful to FMI-LS-BUS `CanTransmit`
semantic fields (`fmi3LsBusCanOperationCanTransmit`).

## Catalogue

| Atom                | Version | wire           | byte_size | mutable_by | read_by | phase   | Description |
|---------------------|---------|----------------|-----------|------------|---------|---------|-------------|
| `can::Id`           | 1       | `uint .size 4` | 4         | initiator  | target  | request | CAN message identifier (11-bit standard or 29-bit extended, per `can::Ide`). |
| `can::Ide`          | 1       | `uint .size 1` | 1         | initiator  | target  | request | Identifier extension: Standard=0 (11-bit), Extended=1 (29-bit). |
| `can::Rtr`          | 1       | `uint .size 1` | 1         | initiator  | target  | request | Remote transmission request: Data=0 (data frame), Remote=1 (remote frame). |
| `can::DataLength`   | 1       | `uint .size 2` | 2         | initiator  | target  | request | Number of valid payload bytes in `can::Data` (0..8 for classic CAN). |
| `can::Data`         | 1       | `bstr`         | 8 (inline)| initiator  | target  | request | Frame payload; classic CAN is up to 8 bytes, of which `can::DataLength` are valid. |

These are the semantic fields only; the FMI-LS-BUS operation header
(`opCode`/`length`) is not represented — the FSS carrier id + meta
play that role, per the same principle as the TLM GP carrier.
