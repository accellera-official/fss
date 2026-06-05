# spi_controller_systemc

A TLM-2.0 SPI bridge with one `simple_target_socket` on the initiator side and one
`simple_initiator_socket` on the memory side. Transactions are routed by address:
writes and reads to `[register_base, register_base + 0x1000)` are satisfied from an
internal byte array (no downstream forwarding); accesses to
`[memory_base, memory_base + memory_size)` are rebased to address 0 and forwarded to
the downstream memory target. All `b_transport` accesses incur a synthetic 20 ns delay
added to the timing annotation `t` (loose-timing pattern — no `wait()` is called).
DMI is granted only for the memory region, with addresses rebased to the system view;
DMI invalidations from the memory target are similarly rebased before propagating
upstream. The CCI parameters `register_base`, `memory_base`, and `memory_size` must
agree with those of the connected initiator (both default to 0x0/0x1000/0x1000, matching
`spi_initiator_systemc`; override both in the same broker if you need different values).

The register at offset `naughty_address` (default 0xF00) deliberately calls `wait()`
inside `b_transport` for `naughty_wait` (default 1 ns), violating the TLM-2.0
synchronous-handler rule. This register exists solely for testing FSS wrappers against
spec-violating targets; real targets must not do this.
