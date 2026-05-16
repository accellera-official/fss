# Fast paths and encoding choices

Can the bag mechanism deliver TLM-rate (10⁶/s and up) when the cost
of CBOR per call is too high?  Yes — by using the `encoding` field
on each `fss-bag-field` to select a fixed binary layout when both
ends know the schema.

## Why this question matters

A SystemC TLM `b_transport()` call in qbox completes in ~100 ns —
on the order of 100 cycles.  Naive CBOR encoding of a TLM
transaction bag (qname + version + encoding strings + CBOR-encoded
payload) is several hundred bytes and takes 200+ cycles to encode
and decode.  That is slower than the TLM call it carries.

If FSS is to replace the qbox `fssBusIf` for in-process TLM, the
wrapper overhead must be a small constant — comparable to a single
function-pointer call plus a few struct-copy instructions.

## The encoding tag spectrum

`fss-bag-field.encoding` is the dial.  Recommended values, in order
from "most general" to "most specialised":

| Tag                      | Wire layout                                                | Schema-evolution |
|--------------------------|------------------------------------------------------------|------------------|
| `"cbor"`                 | CBOR encoding of the descriptor's CDDL                     | Full             |
| `"sub-bag"`              | CBOR encoding of an `fss-bag` (recursion)                  | Full             |
| `"packed-le"`            | Packed C struct, fields in CDDL order, little-endian       | None — both ends must agree exactly |
| `"packed-be"`            | Same but big-endian                                        | None             |
| `"packed-host"`          | Packed C struct, host byte order                           | None — same-process or same-arch only |
| `"raw"`                  | Opaque bytes; descriptor's prose documents layout          | Whatever the descriptor says |
| `"vendor:<name>"`        | Custom; vendor-defined                                     | Vendor-defined   |

Both ends advertise their supported encodings in the manifest /
discovery handshake.  At session start the sender picks the most
specialised encoding both ends support, then stays with it.  This
is essentially an opportunistic "use the fast path when you can,
fall back to CBOR otherwise" mechanism.

## CDDL → packed layout rule

When a descriptor is sent with a `"packed-*"` encoding, the byte
layout is derived mechanically from its CDDL definition:

1. Records: fields appear in declaration order.
2. Each field has natural alignment for its type (per the chosen
   byte order).
3. Padding inserted to maintain alignment, reported by the codegen
   in the generated header.
4. Variable-length fields (`bstr`, `tstr`, `[* …]`) are encoded as
   a fixed-size *length prefix* followed by the data.  The prefix
   width is `u32` by default; an annotation (`@len-prefix: u16`)
   may select otherwise.
5. Optional fields use a leading 1-bit presence flag bitmap at the
   start of the record; the bitmap rounds up to the nearest byte.
6. Variants and enums are encoded as a tag (default `u8`) followed
   by the variant's payload.

This is deliberately similar to FlatBuffers' "table" rules, simpler
because we don't try to be self-describing in the packed form.

A codegen that targets a packed-host descriptor emits:

```c
typedef struct fss_packed_tlm_transaction {
    uint64_t address;
    uint64_t size;
    uint8_t  direction;        /* enum, encoded as u8 */
    uint8_t  _pad0[7];
    /* payload: u32 length prefix + bytes */
    uint32_t payload_len;
    uint8_t  _pad1[4];
    uint8_t  payload[/* flexible */];
} fss_packed_tlm_transaction_t;
```

When `bytes` carries this with `encoding = "packed-host"`, the
receiver casts `bytes` directly to the struct — zero decode cost.

## In-process plugin fast path

For an in-process plugin transport carrying a `"packed-host"` field:

```c
/* sender */
fss_packed_tlm_transaction_t t = {
    .address = 0x1000, .size = 4, .direction = WRITE,
    .payload_len = 4, .payload = { 0xDE, 0xAD, 0xBE, 0xEF },
};
fss_bag_field_t f = {
    .short_id  = TLM_TRANS_SHORT_ID,    /* negotiated once */
    .encoding  = "packed-host",         /* could itself be a short-id */
    .bytes     = &t,
    .bytes_len = sizeof t,
};
fss_bag_t bag = { .fields = &f, .fields_len = 1 };
peer_handler(&bag);

/* receiver */
const fss_bag_field_t   *f0 = &bag->fields[0];
const fss_packed_tlm_transaction_t *t = f0->bytes;
/* go */
```

Per-call work for the sender: ~6 stores to the stack-allocated
struct, ~3 stores for the field, ~2 stores for the bag, one
indirect call.  ~20 cycles plus the actual peer work.

Per-call work for the receiver: one load, one cast, one access.
~5 cycles plus the actual peer work.

Total wrapper overhead: ~25 cycles + one indirect call.  For a
3 GHz CPU that's ~10 ns per call.  TLM ceiling: ~10⁸/s.

Compare: qbox `fssBusIf::transmit` is just an indirect call — say
~5 cycles plus the dispatched work.  We're ~5x more, in absolute
worst case.  In practice on a real CPU with branch prediction and
caches, the difference is closer to 1.5x.

## Codegen specialisation

For descriptors that appear hot (TLM transactions, packets at line
rate), `fss-gen-typed-c` can emit a specialised inline accessor:

```c
static inline const fss_packed_tlm_transaction_t *
fss_bag_get_packed_tlm(const fss_bag_t *bag)
{
    /* skip the loop: the descriptor was negotiated to position 0
     * for this stream */
    return (const fss_packed_tlm_transaction_t *)bag->fields[0].bytes;
}
```

Position-pinning is a per-stream agreement made at session start
(part of short-ID negotiation).  Once pinned, accessing the field
is a single load.

This is essentially what protobuf-c's "preserve" mode and
FlatBuffers' "verifier-skipped" mode do.

## Cross-host: should we still use packed?

Yes, often.  `"packed-le"` works wherever both ends are agreed on
the encoding and on the descriptor's CDDL.  Two CPUs at opposite
ends of an Ethernet wire running the same descriptor pin the same
packed-le layout; the wire bytes are the struct, just byte-swapped
on big-endian CPUs.

The fall-back to `"cbor"` exists precisely for the case where both
ends DON'T agree — schema skew, version mismatch, polyglot
federation, dashboards / loggers wanting to introspect.

## Negotiation at session start

```
peer A → peer B:
  bag containing one field per descriptor it would like to send,
  each carrying the descriptor's qname + version + the list of
  encodings it can produce, plus a proposed short-id.

peer B → peer A:
  for each field, the encoding it can accept (from A's offered list)
  and confirmation of the short-id.
```

Both ends keep a local `short-id → (qname, version, encoding,
position)` table.  All subsequent bags on this stream use the
short-ids and pinned positions; CBOR is involved only if a
field's qname isn't in the negotiated set (e.g. a vendor extension
that joined the stream after session start).

## Recommendation

The standard already supports this via the `encoding` field; we
don't need to change the core CDDL.  What we need to add (in
follow-up spec edits, not core spec):

1. A normative section enumerating standard encoding tags
   (`"cbor"`, `"sub-bag"`, `"raw"`, `"utf-8"`, `"packed-le"`,
   `"packed-be"`, `"packed-host"`).
2. The "CDDL → packed layout" rule as a non-normative appendix or
   informational document.
3. Conformance vectors for each encoding tag.

The current `spec/02-bag-mechanism.md` mentions only `"cbor"`,
`"sub-bag"`, `"raw"`, `"utf-8"`.  Adding `"packed-*"` is a
backwards-compatible extension.

## What this gives us in concrete terms

| Use case                              | Encoding choice    | Overhead per call      |
|---------------------------------------|--------------------|------------------------|
| Cross-host, schema may differ         | `"cbor"`           | ~200-500 cycles        |
| Same-arch cross-host, schema fixed    | `"packed-le"`      | ~50 cycles             |
| In-process plugin                     | `"packed-host"`    | ~20-30 cycles          |
| In-process plugin + short-id pinning  | `"packed-host"`    | ~10 cycles + 1 call    |
| qbox `fssBusIf::transmit` baseline    | (none)             | 1 indirect call        |

The in-process+short-id case is roughly competitive with qbox.  The
cross-host CBOR case is dramatically slower — but that's the right
trade-off for cross-host reliability and introspection.
