# fss_simple_initiator_systemc

An FSS artefact wrapping the minimal SystemC TLM **initiator**
[`simple_initiator_systemc`](../../example-models/simple_initiator_systemc).

It is the initiator-socket counterpart of [`fss_spi_memory_systemc`](../fss_spi_memory_systemc)
(a target).  The model is a top module with one
`tlm_utils::simple_initiator_socket` and an `SC_THREAD` that writes
`0xDEADBEEF` to address 0, reads it back, compares, and prints
`FEDERATION PASS` / `FEDERATION FAIL`.

The artefact wrapper (`languages/systemc-tlm`) discovers the initiator socket
on `get_endpoint("socket")` and binds it to its outbound bridge, so the
model's `b_transport` becomes a TLM carrier delivered to whatever peer the
host bound `socket` to.  The model itself contains no FSS code — it runs the
same whether bound to a local target or a remote one across a federation.

Exercised by [`fss_sc_sc_federation`](../../federations/fss_sc_sc_federation),
which binds this initiator to the `fss_spi_memory_systemc` target over the
in-proc transport.
