# transport_bench

A hot-path **send latency** micro-benchmark for FSS transport plugins, and a
demonstration of what "the transport is a swappable plugin" does — and does
not — buy you.

```
transport_bench inproc <libfss_inproc.so> <libfss_echo.so> [N]
transport_bench shm    <libfss_shm.so>                     [N]
```

Both modes bind an endpoint and time a loop of `N` `ep.send()` calls of a
16-byte flat carrier.

## What it measures

| mode   | what one send does                                              | crosses a process boundary? |
|--------|------------------------------------------------------------------|-----------------------------|
| inproc | one indirect call → peer's `receive` (the identity in-proc bind) | no                          |
| shm    | `sem_wait` + `memcpy` into a ring slot + `sem_post` (SPSC)        | yes — to a forked reader    |

## Representative numbers (Apple Silicon, Release)

```
inproc:  ~2.5 ns/send     (N=200k)
shm:     ~710 ns/send     (N=50k, ~280×)
```

The ~280× gap is **not** a race between equals — it is the cost of crossing a
process boundary. inproc is a function call within one address space; shm
carries the bytes to a separate process via a semaphore-gated ring. They do
different jobs.

## On "swapping" transports

The transport ABI (`fss/transport_abi.h`) is identical for both, so the host
code that resolves the factory + uses the vtable is byte-for-byte the same.
But a plugin swap is only transparent when the **carrier and interaction are
transport-portable**. The two transports implement different *deployment
models*:

- **inproc** hosts artefacts (`open("node=dll")` dlopens them), resolves their
  endpoints (`get_endpoint`), and binds endpoint-to-endpoint **in one process**
  — carriers may be live in-process objects (e.g. a `tlm_generic_payload*`,
  Path 1) with a synchronous response on the shared object.
- **shm** bridges **two processes**: `open` loads no artefact (returns a
  sentinel), `get_endpoint` returns NULL, and it copies `≤64` flat bytes
  one-way into a ring (no response path, no meta).

So the SystemC↔SystemC federation (`examples/fss_sc_sc_federation`) — which
relies on an in-process live-payload carrier and a synchronous b_transport
response — cannot be ported to shm by changing the plugin path alone. Crossing
a process boundary requires a by-value, serialized carrier and a request/reply
protocol. The swap is trivial *at the ABI*; portability is a property of the
*carrier + interaction*, not the transport.
