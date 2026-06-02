# Efficient on-machine transport — does Zenoh cover it, or do we build?

Question: for a high-efficiency *same-machine* FSS transport (shared-memory
payloads + an inter-process wakeup), does Zenoh give us a cross-platform
answer, or must we build one?

Investigated against the actual sources: `eclipse-zenoh/zenoh-c` and the
`zenoh-shm` crate in `eclipse-zenoh/zenoh` (2026-05).

## What Zenoh actually provides

**SHM payloads — cross-platform, but opt-in and unstable.**
- The SHM *segment* layer is genuinely cross-platform: `zenoh-shm/src/shm/unix.rs`
  (`shm_open`/`mmap`) **and** `shm/windows.rs` (`CreateFileMapping` /
  `MapViewOfFile` / `OpenFileMapping`). So zero-copy SHM buffers map on
  Linux, macOS, and Windows.
- It is gated behind **two non-default build flags** —
  `ZENOHC_BUILD_WITH_UNSTABLE_API` + `ZENOHC_BUILD_WITH_SHARED_MEMORY` — i.e.
  explicitly **unstable**. The C API is the `z_*shm*` / `z_posix_shm_provider_new`
  family.
- It carries a **watchdog** subsystem: background periodic threads validating
  buffer liveliness so a crashed peer can't corrupt/leak shared buffers.
  Robust, but real background-thread overhead; the source itself warns of
  timeouts "in case of a heavy congested system".

**The notification/wakeup path — NOT cross-platform-efficient.**
This is the gap. SHM only carries the *payload*; the *signal* ("data is
ready") still rides a Zenoh transport **link**. The local link options are:

| link | platforms | note |
|---|---|---|
| `unixpipe` | POSIX only | fast local |
| `unixsock_stream` | POSIX only | fast local |
| `vsock` | Linux only | VM sockets |
| `tcp` | all | loopback — syscall + TCP stack per message |
| quic / tls / ws / udp / serial | — | not for fast local |

There is **no Windows named-pipe or event-object link**. On Windows the
signalling path falls back to **TCP loopback**. So Zenoh's *fast* local
notification is POSIX-only; its cross-platform notification is the slow path.

## Verdict

Zenoh solves the **payload** half cross-platform (SHM buffers map everywhere)
but **not** the **notification** half cross-platform (fast local links are
POSIX-only; Windows = TCP loopback). It is also a heavy, unstable-flagged
dependency for what FSS wants as a lean reference transport.

So: **Zenoh does not give us a turnkey cross-platform "SHM + IPC-event"
local transport.** Two viable paths:

### Option A — build a lean FSS SHM transport (recommended for the reference)

A purpose-built same-machine transport, dependency-light, genuinely
cross-platform:
- **Payload + queue:** a fixed SHM segment (POSIX `shm_open`+`mmap`;
  Windows `CreateFileMapping`+`MapViewOfFile` — ~the same ~200 LOC the
  zenoh segment layer is) holding an SPSC/MPSC ring of carrier slots.
- **Doorbell (the inter-process event):** the cross-platform-portable
  primitives are a **named semaphore** (`sem_open` / `CreateSemaphore`) or a
  futex-style wait (`futex` on Linux, `WaitOnAddress` on Windows, a
  process-shared `pthread_cond` on macOS). Wrap one behind a 3-call
  `doorbell_{create,signal,wait}` shim.
- Maps cleanly onto the existing transport vtable (`open`/`get_endpoint`/
  `bind`/`send`) — the carrier's `data_ptr`/`meta_ptr` become offsets into
  the SHM segment (which the wire form already anticipates).
- Estimated ~600–1000 LOC + per-platform doorbell. Well-understood; no
  external runtime.

### Option B — adopt iceoryx2 (purpose-built, cross-platform)

`eclipse-iceoryx/iceoryx2` is a Rust zero-copy IPC middleware **designed**
for exactly this: cross-platform (Linux/macOS/Windows/FreeBSD) SHM + an
event/notifier mechanism, with a C/C++ API. If we want to *not* maintain the
SHM+doorbell ourselves, it is the strongest off-the-shelf fit — closer to the
need than Zenoh's SHM. Cost: another sizeable dependency and a Rust runtime.

## Recommendation

Keep **Zenoh as the network/cross-host transport** (where it excels), and for
the same-machine fast path build **Option A** — a small FSS SHM transport
with a cross-platform doorbell. It is dependency-light, matches FSS's lean
reference ethos, and is the only path that gives uniform efficiency on
Windows as well as POSIX. Evaluate **iceoryx2** before writing the doorbell
if we'd rather adopt than build.

Not yet started — this note records the investigation; the transport is a
separate work item.
