# fss_sc_sc_federation

A **SystemC ↔ SystemC federation**: two independent SystemC artefacts, each
with its own statically-embedded kernel, wired together over the in-proc
transport.

```
  fss_simple_initiator_systemc             fss_spi_memory_systemc
  ┌────────────────┐                       ┌────────────────┐
  │ initiator       │   TLM carrier         │  spi_memory     │
  │  socket  ───────┼──── bind ────────────▶│  socket (target)│
  │  (writes/reads) │   (in-proc identity)  │  4 KiB RAM      │
  └────────────────┘                       └────────────────┘
       ini node                                  mem node
```

`federation.c` (pure C) opens both modules as in-proc nodes, binds the
initiator's `socket` endpoint to `mem/socket`, then drives the lifecycle:
start the **target first**, then the initiator.  The initiator's `SC_THREAD`
writes `0xDEADBEEF` to address 0, reads it back across the federation, and
prints `FEDERATION PASS` — the ctest oracle (`fss_sc_sc_federation`).

This is the first federation between two real SystemC kernels: the
initiator's `b_transport` is bridged to a Path-1 TLM carrier
(`languages/systemc-tlm`, `initiator_stub`) and delivered to the target's
receive, which dispatches the live generic payload on its own kernel thread.

## Run

```
ctest -R fss_sc_sc_federation --output-on-failure
```
