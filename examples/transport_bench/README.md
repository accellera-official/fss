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

| mode   | what one send does                                              | copies the payload? | crosses a process boundary? |
|--------|------------------------------------------------------------------|---------------------|-----------------------------|
| inproc | one indirect call → peer's `receive` (the identity in-proc bind) | no — by reference   | no                          |
| shm    | `sem_wait` + `memcpy` into a ring slot + `sem_post` (SPSC)        | **yes** (v0.1)      | yes — to a forked reader    |

**The shm path is NOT zero-copy.** The v0.1 transport does exactly one
`memcpy` per send (the sender's buffer → the ring slot; `shm.c` `shm_write_slot`).
That is the interim shortcut, *not* the intended SHM design — the target is a
shared arena where the carrier is held by reference and only a doorbell is
signalled (see "On the copy" below).

## Representative numbers (Apple Silicon, Release)

```
inproc:  ~2.5 ns/send     (N=200k)
shm:     ~710 ns/send     (N=50k, ~280×)
```

The inproc number is a function call within one address space (zero-copy). The
shm number is **dominated by the two semaphore ops** (the cross-process
doorbell), which any cross-process transport pays. At a 16-byte payload the
v0.1 `memcpy` is in the noise — so this number does *not* isolate, demonstrate,
or measure zero-copy. It is the doorbell cost plus a negligible small copy.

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
  sentinel), `get_endpoint` returns NULL, and (in v0.1) it copies `≤64` flat
  bytes one-way into a ring (no response path, no meta).

So the SystemC↔SystemC federation (`examples/fss_sc_sc_federation`) — which
relies on an in-process live-payload carrier and a synchronous b_transport
response — cannot be ported to shm by changing the plugin path alone. The swap
is trivial *at the ABI*; portability is a property of the *carrier +
interaction*, not the transport.

## On the copy (and why crossing a boundary need not mean copying)

Crossing a process boundary does **not** inherently require copying or
serialising. The v0.1 `memcpy` is an implementation shortcut, not a law. The
intended SHM design is **zero-copy by reference**: bulk-allocate the carrier
*and* its data region in the shared arena, and either map the segment at the
same base in both processes (`MAP_FIXED`, iceoryx-style — pointers valid
verbatim) or use offset/relative pointers (the receiver aliases arena bytes via
a pointer fixup, still no copy). The data never moves; only a doorbell is
signalled. The vtable is irrelevant: the non-owning process never dispatches
virtually on the object (accessors are non-virtual; the GP dtor never fires
across), so a stale vptr is just bytes nobody reads.

What a zero-copy TLM-over-SHM federation still needs — none of it a copy:
1. **arena allocation discipline** — the initiator's `gp` + payload come from
   the arena, not the stack (an allocator the transport hands out);
2. **a reply doorbell** — `b_transport` is synchronous call-return, so the
   initiator waits for the target to write status/read-data back into the same
   arena object (v0.1 is one-way SPSC);
3. **a per-process artefact model** — each side is its own process with its own
   kernel (the natural federation shape).

This benchmark measures the v0.1 copy path; a zero-copy arena transport would
pay the same doorbell cost but no payload copy — identical at 16 B, diverging
sharply as the payload grows.
