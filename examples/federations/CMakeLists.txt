# federations — wire >= 2 components together over a transport.
#
# These assemble artefacts (../fss-artefacts) and/or models into a running
# multi-component system. Each gates on the targets + toolchains it needs.

if(TARGET fss_inproc)
    add_subdirectory(fss_inproc_multinode)
else()
    message(STATUS "examples/federations/fss_inproc_multinode skipped — fss_inproc not built")
endif()

if(TARGET fss_shm AND TARGET fss-known-carrier-can)
    add_subdirectory(fss_shm_can)
else()
    message(STATUS "examples/federations/fss_shm_can skipped — needs fss_shm + fss-known-carrier-can (jsonnet/python3)")
endif()

# Phase-1 smoke: shm's universal open() hosts fss_minimal_echo in-process and a
# carrier round-trips to it (proves open()=instantiate+connect on shm).
if(TARGET fss_shm AND TARGET fss_minimal_echo)
    add_subdirectory(fss_shm_hosted_echo)
else()
    message(STATUS "examples/federations/fss_shm_hosted_echo skipped — needs fss_shm + fss_minimal_echo")
endif()

# Transport-agnostic request/reply test: proves the cross-process return-path
# (status + in-place write-back).  Runs over the SHM reply-ring always, and over
# zenoh query/reply when fss_zenoh was built.  Needs fss_shm at minimum.
if(TARGET fss_shm)
    add_subdirectory(fss_roundtrip)
else()
    message(STATUS "examples/federations/fss_roundtrip skipped — needs fss_shm")
endif()

# Zenoh pub/sub one-way CAN test (the immutable / fan-out shape).  Only when the
# zenoh transport was built and the CAN carrier id is available.
if(TARGET fss_zenoh AND TARGET fss-known-carrier-can)
    add_subdirectory(fss_zenoh_can)
else()
    message(STATUS "examples/federations/fss_zenoh_can skipped — needs fss_zenoh + fss-known-carrier-can")
endif()

# SystemC<->SystemC federation: wires fss-artefacts/fss_simple_initiator_systemc
# (initiator socket) to fss-artefacts/fss_spi_memory_systemc (target socket)
# over in-proc.  Gated on both artefact targets existing.
if(TARGET fss_simple_initiator_systemc AND TARGET fss_spi_memory_systemc)
    add_subdirectory(fss_sc_sc_federation)
else()
    message(STATUS "examples/federations/fss_sc_sc_federation skipped — needs fss_simple_initiator_systemc + fss_spi_memory_systemc")
endif()

# TLM b_transport over zenoh: the pointer-payload (txn::Data) is inlined by the
# generic serializer so a real b_transport crosses the wire.  Needs the zenoh
# transport, in-proc (to load the target artefact), and the SystemC memory
# artefact.
if(TARGET fss_zenoh AND TARGET fss_inproc AND TARGET fss_spi_memory_systemc)
    add_subdirectory(fss_tlm_over_wire)
else()
    message(STATUS "examples/federations/fss_tlm_over_wire skipped — needs fss_zenoh + fss_inproc + fss_spi_memory_systemc")
endif()

# TLM b_transport over SHM: the SHM counterpart of fss_tlm_over_wire — proves the
# pointer-payload (txn::Data) is serialised/deserialised + applied back across the
# shared-memory reply-ring.  Needs fss_shm, in-proc, and the SystemC memory.
if(TARGET fss_shm AND TARGET fss_inproc AND TARGET fss_spi_memory_systemc)
    add_subdirectory(fss_tlm_over_shm)
else()
    message(STATUS "examples/federations/fss_tlm_over_shm skipped — needs fss_shm + fss_inproc + fss_spi_memory_systemc")
endif()

# Rust artefact federation: C host -> inproc -> Rust CAN target.
add_subdirectory(fss_can_inproc_to_rust)

# SystemC artefact federation: C host -> inproc -> SystemC CAN target (verifies
# the SC CAN device + the binding's inline-txn::Data mapping).
add_subdirectory(fss_can_inproc_to_systemc)

# Faithful all-SystemC CAN chain: initiator -(TLM)-> controller -(can::frame)->
# device, proving the controller's derive + the live-gp fast path.
add_subdirectory(fss_can_chain_sc)

# All-SystemC CAN time-sync bench: paced initiator + queued controller (both
# free-running) with fss/time bound both ways — exchanges time windows.
add_subdirectory(fss_can_timesync_sc)

# Python receiver federation: forked sender -> SHM -> Python CAN target.
add_subdirectory(fss_can_shm_to_python)

# 3-node chain: initiator -> controller (bridge) -> memory.
if(TARGET fss_simple_initiator_systemc AND TARGET fss_spi_controller_systemc AND TARGET fss_spi_memory_systemc)
    add_subdirectory(fss_sc_spi_chain)
else()
    message(STATUS "examples/federations/fss_sc_spi_chain skipped — needs the 3 SystemC artefacts")
endif()
