# FSS benchmark results

Measured TLM-rate cost across every transport.

## Setup

- macOS 14, Apple M-series silicon
- Builds: `RelWithDebInfo` (`-O2 -g`)
- Each benchmark runs a 1-byte write to a memory-mapped target
- The "target" does the same work in every benchmark: bounds check
  plus `memcpy` of 1 byte
- Numbers are warm (1000 iterations to prime caches before timing
  starts)

## Results

| Benchmark                                       | Iterations | ns/call | calls/s    | vs baseline |
|-------------------------------------------------|-----------:|--------:|-----------:|------------:|
| baseline (raw fnptr)                            | 10 000 000 |     0.3 | 3.5 G/s    | 1×          |
| in-proc-plugin (heap, clear/call)               |  1 000 000 |   183.7 | 5.4 M/s    | 612×        |
| **in-proc-plugin (pre-filled, update)** ★       |  1 000 000 |  **92.3**| **10.8 M/s**| **308×**   |
| **in-proc-plugin (fast path direct)** ★★        |  1 000 000 | **2.2** | **449 M/s**| **7×**      |
| SystemC + FSS wrapper (bag, FSS_DISABLE_FAST_PATH=1) | 200 000 | 37.0 | 27.0 M/s  | 123×        |
| **SystemC + FSS wrapper (fast path)** ★★        |    200 000 | **25.9**| **38.5 M/s**| **86×**    |
| **TLM-2.0 native bind (no FSS)** ☆              |    200 000 | **27.7**| **36.0 M/s**| **92×**    |
| **TLM-2.0 FSS-orchestrated** ☆                  |    200 000 | **25.7**| **38.9 M/s**| **86×**    |
| FMI 3.0 + CBOR + FSS plugin                     |    100 000 | 2 988.2 | 0.33 M/s   | 9 960×      |
| **FMI 3.0 (fast path direct)** ★★               |    100 000 | **2.5** | **395 M/s**| **8×**      |
| **SystemC → FMI → FSS plugin (fast path)** ★★   |    200 000 |  **36.2**| **27.6 M/s**| **121×**   |
| Zenoh + CBOR (cross-process)                    |     20 000 | 101 107 | 9.9 K/s    | 337 000×    |
| **SystemC ↔ Zenoh ↔ FMI** (cross-process)       |      5 000 | 108 467 |  9.2 K/s   | 361 000×    |

★ Pre-filled bag — bag built once at startup with all qname/version/encoding
strings in the arena.  On each call only the address and payload bytes are
updated in-place via `fss_bag_update_bytes()`.  No arena rewind, no string
copies, no allocator on the hot path.

★★ Capability-negotiated direct fast path — at construct time the
peer is probed for support; if it says yes, the wrapper installs
its handler as a delegate and `b_transport` becomes one indirect
call into a flat-struct handler.  No bag, no allocation, no string
lookup on the hot path.

☆ TLM-2.0 native + FSS-orchestrated have **identical performance**
within measurement noise.  FSS uses bag exchange to discover the
peer's `tlm_target_socket *` and bind it to the initiator's socket
during elaboration.  After bind, `b_transport` is native SystemC —
**FSS is not in the data path at all.**

## FSS usage modes

Rather than an "optimisation journey", these results show a spectrum of
FSS usage modes — each appropriate for different contexts:

| Mode | Mechanism | ns/call | Best for |
|------|-----------|--------:|----------|
| **Heap bag** | `fss_bag_t {0}` + `fss_bag_clear()` per call | 183.7 | Prototyping; correctness first |
| **Pre-filled bag** | Build once; `fss_bag_update_bytes()` per call | 92.3 | Schema-evolving hot path; still fully FSS |
| **Fast-path delegate** | Probe at connect; peer returns fnptr | 2.2–36 | In-proc or SystemC peers; max throughput |
| **TLM socket pass-through** | FSS discovers `tlm_target_socket*`; binds directly | 25.7 | SystemC-to-SystemC; FSS only orchestrates |
| **Cross-process (Zenoh)** | CBOR bag over TCP loopback | ~100 000 | Heterogeneous processes; transport ceiling |

The key insight: **FSS is not a fixed-cost layer**.  The bag mechanism is
the universal slow path; capability negotiation at connect time lets the
wrapper step out of the data path entirely.

## What "pre-filled bag" actually does

At constructor time, the wrapper calls `prefill_bag()` which builds the
request bag once with all four fields (address, size, direction, payload)
fully populated — qname, version, encoding strings all copied into the
arena.  On each `b_transport` call, only the two fields that change are
updated:

```c
fss_tlm_address_t a = { "system", gp.get_address() };
fss_bag_update_bytes(&req_, addr_idx_,    &a,                sizeof a);
fss_bag_update_bytes(&req_, payload_idx_, gp.get_data_ptr(), gp.get_data_length());
fss_bag_reset(&resp_);
plugin_handler_(plugin_node_, "tlm-in", &req_, &resp_);
```

`fss_bag_update_bytes()` writes directly into the arena at the existing
field slot — no arena rewind, no string copies, no allocator.

## What "fast path" actually does

At constructor time, the wrapper sends ONE bag-shaped probe to the
peer, asking "do you support FSS_FASTPATH_TLM_PROBE_QNAME?"  If the
peer can dispatch a flat-struct TLM transaction directly (no bag), it
returns its handler fnptr + ctx in the response.

After that, the wrapper's b_transport reduces to:

```c
fss_fastpath_tlm_txn_t txn = { .address=..., .size=..., ... };
fast_path_handler_(fast_path_ctx_, &txn);
```

One indirect call.  No bag construction, no allocation, no string
lookups.  The path the peer takes (`on_tlm_direct`) does the actual
memory access and a couple of struct field writes.

## What each row measures

### baseline
Bare function-pointer call to `mem_handler(target, &txn)`.  The
"speed of light" of a virtual platform; branch predictor and cache
make this essentially free.

### in-proc-plugin (heap)
Through the FSS plugin C ABI (`stream_handler(node, "tlm-in", req,
resp)`), with each call allocating fresh request and response bags,
populating four typed fields (address / size / direction / payload),
dispatching, reading status from the response, then freeing the
bags' arenas.

### in-proc-plugin (pre-filled)
Same plugin C ABI, but the bag is built once at startup.  Per call:
two `fss_bag_update_bytes()` calls (direct arena writes), one
`fss_bag_reset()` on the response, one dispatch.  No allocator.

### SystemC + FSS wrapper (bag path)
SystemC TLM-2.0 `b_transport` into the wrapper using the pre-filled
bag.  The 37 ns includes TLM-2.0 dispatch overhead plus the two
in-place field updates.

### FMI 3.0 + CBOR + FSS plugin
Master encodes a request bag to CBOR, calls `fmi3SetBinary`, the FMU
shell decodes, calls the FSS plugin, encodes the response, master
calls `fmi3GetBinary` and decodes.  Two CBOR round-trips per
transaction dominate the cost.

### Zenoh + CBOR (cross-process)
Two processes on `tcp://127.0.0.1:17448` exchanging CBOR-encoded
bags via Zenoh queries.  Each transaction is an RPC: encode + send
+ wait for reply + decode.  Most of the time is round-trip latency
through the loopback TCP stack and Zenoh's routing.

## Observations

1. **FSS adds ZERO overhead in the data path** when both peers are
   SystemC modules.  The orchestrator-driven bind takes the same
   25.7 ns/call as a hand-coded native bind — within measurement
   noise.

2. **In-proc fast-path is FASTER than TLM-2.0 itself** (2.2 ns vs
   25.7 ns).  The FSS flat-struct handler skips TLM-2.0's per-call
   ceremony (`tlm_generic_payload` construction, response status
   validation, byte-enable checks).

3. **Pre-filled bag halves the heap cost** (92 ns vs 184 ns) and
   brings the SystemC wrapper bag path to 37 ns — within 1.5× of
   native TLM-2.0.  This is the right mode when the peer doesn't
   support fast-path but the schema is stable.

4. **The fast path is a CAPABILITY, not a hardcoded shortcut.**
   It's negotiated at connect time.  Peers that don't support it
   simply don't reply to the probe with a handle, and the wrapper
   falls back to bag dispatch.

   | Capability qname                                      | Mechanism                          | Best for                  |
   |-------------------------------------------------------|------------------------------------|---------------------------|
   | `…/probe-in-proc-tlm`                                 | Flat-struct fnptr exchange         | C plugin in same process  |
   | `…/probe-tlm-2.0-target-socket`                       | tlm_target_socket pointer exchange | SystemC peers in same process |
   | (none)                                                | Fall back to CBOR-shaped bag       | Cross-process, schema-evolving |

5. **Zenoh's local-loopback RPC ceiling is ~10 K/s.**  100 µs per
   round-trip is the cost of going through TCP loopback + Zenoh
   routing.

6. **Stacking SystemC + FMI on top of Zenoh adds only ~7 µs.**  The
   SystemC↔Zenoh↔FMI bench measures 108 µs; pure Zenoh measures
   101 µs.  The extra layers cost essentially noise compared to
   Zenoh's network round-trip.

## Reproduce

```sh
cmake -B build -DFSS_FETCH_SYSTEMC=ON -DFSS_FETCH_FMI=ON -DFSS_FETCH_ZENOH=ON
cmake --build build --target bench-all
```
