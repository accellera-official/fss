# 05 — ABI conventions

This section is **informative**.  The carrier mechanism (see
[01-carrier.md](01-carrier.md)), field types (see
[02-encodings.md](02-encodings.md)), atoms (see [03-atoms.md](03-atoms.md)),
and protocol identity (see [04-protocols.md](04-protocols.md)) are
the normative parts of FSS.  How a particular language binding or
transport implementation exposes them is convention.

The conventions documented here are the FSS reference C ABI
(`abi/`), shared by the in-process transport, the
SystemC binding, and the load_probe demo.  A pure-Rust FSS stack
would be free to define its own equivalents.

## Endpoint

An **endpoint** is the binding partner: a callback + private state
+ a peer pointer.  Reference C shape:

```c
typedef void (*fss_receive_fn)(void *self, fss_carrier_t *carrier);

typedef struct fss_endpoint {
    void                  *self;
    fss_receive_fn         receive;
    struct fss_endpoint   *peer;
} fss_endpoint_t;
```

Endpoints carry no protocol-type information.  The binder is
responsible for knowing what protocols speak between two endpoints;
mismatched binds surface as runtime failures (the receiver's
carrier-id filter rejects the unexpected carrier).

## Transport

A **transport** routes carriers between bound endpoints.  Reference
C shape (vtable):

```c
typedef struct fss_transport {
    void *self;
    fss_node_t     *(*open)        (void *self, const char *name);
    void            (*close)       (void *self, fss_node_t *node);
    fss_endpoint_t *(*get_endpoint)(void *self, fss_node_t *node, const char *endpoint_name);
    void            (*bind)        (void *self, fss_endpoint_t *a, fss_endpoint_t *b);
    int             (*send)        (void *self, fss_endpoint_t *endpoint, fss_carrier_t *carrier);
} fss_transport_t;
```

`bind` is symmetric: order does not matter.  `send` returns:

```c
enum {
    FSS_SEND_OK          = 0,
    FSS_SEND_UNBOUND     = 1,   /* endpoint has no bound peer */
    FSS_SEND_NO_RECEIVER = 2,   /* peer has null receive callback */
    /* future: FSS_SEND_QUEUE_FULL, FSS_SEND_DISCONNECTED, ... */
};
```

POSIX-shaped: `0` is success, non-zero is a reason.  Carriers are
atomic messages — byte-count semantics from `send(2)` do not apply
(the relevant POSIX analog is `mq_send(3)`).

## Artefact

For the family of transports that load an artefact via `dlopen` +
`dlsym` (in-process today; future FMI-binary, WASM, ...), the
artefact `.dylib`/`.so`/`.dll` exports three C symbols:

```c
fss_node_t     *fss_create      (fss_transport_t *transport, const char *name);
void            fss_destroy     (fss_node_t *handle);
fss_endpoint_t *fss_get_endpoint(fss_node_t *node, const char *endpoint_name);
```

`fss_create` instantiates the artefact and returns an opaque handle;
`fss_get_endpoint` resolves a named endpoint on the handle (names
are local to the artefact's namespace; the transport prepends any
hierarchical prefixes); `fss_destroy` tears it down.

This convention only applies to binary-loader transports.  Out-of-
process transports (e.g., zenoh) run the artefact as a separate
process that talks the transport's wire protocol; no entry-point
ABI is involved.

## Multi-artefact libraries (forward compatibility)

The reference convention is one artefact type per `.dylib` (singleton
symbols).  A future spec revision MAY define an optional
`fss_artefact_manifest()` entry point that exposes multiple types
from one library; loaders SHOULD prefer it when present and fall
back to `fss_create` otherwise.

## Consuming a carrier's fields

A receiver accesses data-region fields by one of two strategies, by
which it picks itself — the carrier format supports both:

- **Known id (compile-time).**  The receiver recognises `carrier->id` as
  a protocol it was built against, so it already knows every field's
  offset.  It treats `data_ptr` as that layout and accesses fields
  directly — a single integer compare, then fixed-offset reads/writes,
  no meta parsing.  This is the common case: a federated model, a
  protocol-specific handler, the hand-written `known_carriers/tlm`
  binding.  Accessors are written by hand against the composition's
  offsets (read from `tools/fss_compile.py`); no generator is required.

- **Unknown id (runtime).**  A generic consumer — an inspector, router,
  bridge, or pretty-printer that did not compile against this protocol —
  walks the meta once to resolve `qname → byte_offset`, and SHOULD cache
  the result keyed by `(id, qname)` so subsequent access is a lookup, not
  a re-parse.  This resolver is protocol-independent: one piece of library
  code per language, not per protocol.

Both read the same flat data region; they differ only in whether the
offset table is known ahead of time or recovered from the meta.  FSS
does not mandate either — a receiver uses whichever fits what it knows.

## C-side mirrors

The reference headers are:

- `abi/include/fss/carrier.h` — carrier struct.
- `abi/include/fss/endpoint.h` — endpoint type.
- `abi/include/fss/transport_abi.h` — transport vtable.
- `abi/include/fss/artefact_abi.h` — artefact entry points.
