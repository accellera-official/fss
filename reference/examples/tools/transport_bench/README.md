# transport_bench

A hot-path **send latency** micro-benchmark for FSS transport plugins, and a
demonstration of what "the transport is a swappable plugin" does — and does
not — buy you.

```
transport_bench inproc <libfss_inproc.so> <libfss_minimal_echo.so> [N]
transport_bench shm    <libfss_shm.so>                     [N]
```

Both modes bind an endpoint and time a loop of `N` `ep.send()` calls of a
16-byte flat carrier.

## What it measures

| mode   | what one send does                                              | copies the payload? | crosses a process boundary? |
|--------|------------------------------------------------------------------|---------------------|-----------------------------|
| inproc | one indirect call → peer's `receive` (the identity in-proc bind) | no — by reference   | no                          |
| shm    | `sem_wait` + `memcpy` into a ring slot + `sem_post` (SPSC)        | **yes** (v0.1)      | yes — to a forked reader    |

**The shm path copies the payload into the ring slot** (`shm.c`
`shm_write_slot`) — one `memcpy` per send. This is a deliberate design choice,
not a shortcut: we measured the alternative (a zero-copy shared arena) and found
the copy is irrelevant next to the real cost, the cross-process doorbell (see
"Why copy" below).

## Representative numbers (Apple Silicon, Release)

```
inproc:  ~2.5 ns/send     (N=200k)
shm:     ~710 ns/send     (N=50k, ~280×)
```

The inproc number is a function call within one address space (zero-copy). The
shm number is **dominated by the two semaphore ops** (the cross-process
doorbell), which any cross-process transport pays. The `memcpy` of the payload
is in the noise — see below.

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
  sentinel), `get_endpoint` returns NULL, and it copies the flat payload
  (`≤64` bytes) one-way into a ring slot (no response path, no meta).

So the SystemC↔SystemC federation (`reference/examples/fss_sc_sc_federation`) — which
relies on an in-process live-payload carrier and a synchronous b_transport
response — cannot be ported to shm by changing the plugin path alone. The swap
is trivial *at the ABI*; portability is a property of the *carrier +
interaction*, not the transport.

## Why copy (and not a zero-copy shared arena)

A zero-copy SHM transport is possible — bulk-allocate the carrier in a shared
arena and pass it by offset (and, for objects holding absolute pointers like a
`tlm_generic_payload`, map the segment at the same address in both processes
via `MAP_FIXED`). We built and measured it. The conclusion: **it is not worth
the cost, because the payload copy is negligible against the doorbell.**

Measured on Apple Silicon (a cross-process ping-pong spike):

| cost                          | ns       |
|-------------------------------|----------|
| one-way semaphore doorbell    | ~2,450   |
| `memcpy` 16 B (register txn)  | ~4       |
| `memcpy` 4 KB                 | ~53      |
| `memcpy` 64 KB                | ~677     |

Even a full 64 KB copy is under a third of a *single* doorbell, and a
synchronous round-trip pays two. At realistic transaction sizes the copy is
~4 ns against a ~2,450 ns wakeup — three orders of magnitude smaller. The
zero-copy machinery (a shared-arena allocator, offset bookkeeping, and a
fragile same-address `MAP_FIXED` mapping that can fail between unrelated
processes) buys nothing measurable. So the transport copies the flat payload
into the slot — simple, robust, and free in practice.

We also tested whether a faster doorbell primitive helps: macOS
`os_sync_wait_on_address` (the futex-equivalent) measured **identical** to the
named semaphore (~2,450 ns). The cost is the cross-core wakeup + reschedule,
not the kernel object — so blocking IPC has a ~2.4 µs portable floor on this
machine. The only thing that beats it is **spinning** (~40 ns one-way), which
pins a core; if an application genuinely needs that, it is a *different
transport* (a busy-poll variant), not a tweak to this one.
