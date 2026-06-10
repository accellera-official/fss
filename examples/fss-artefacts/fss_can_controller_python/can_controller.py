"""can_controller.py — faithful CAN controller in Python (python-loader artefact).

The Python counterpart of fss_can_controller_systemc / _rust.  It receives a
round-trip TX register-WRITE on "tx" (flat tlm::transaction) and DERIVES a
can::frame, forwarded one-way on "can_tx".  Two carriers meet here: a TLM txn in,
a can::frame out — a real translate.

A Python controller can't take a C++ producer's native fast path (the core::TypeId
carried in-proc won't match its runtime), but it doesn't need to: it ACCEPTS both
the live carrier (FSS_TLM_LIVE_ID, in-proc — data_ptr is the live C++ object) and
the flat one (FSS_TLM_FLAT_ID, off a wire) and reads fields at the meta-described
offsets, identical for both (the flat form only drops core::TypeId).  txn::Data is
an fss:local-ptr; in-proc it points at the live gp's payload, over a wire the
transport re-points it into a scratch buffer — either way ctypes.string_at reads
it.  Interoperating in-proc via the meta is the whole point of the standard.

Loader contract: fss_create(name) -> obj; obj.endpoints(); obj.receive(carrier_id,
data) -> a (out_name, carrier_id, data, meta) send-spec to forward.
"""
import ctypes
import struct

from tlm_flat import (
    FSS_TLM_LIVE_ID,
    FSS_TLM_FLAT_ID,
    FSS_TLM_OFF_txn_Locator,
    FSS_TLM_OFF_txn_Length,
    FSS_TLM_OFF_txn_Data,
)
from can_flat import (
    FSS_CAN_FLAT_ID,
    FSS_CAN_FLAT_META,
    FSS_CAN_OFF_txn_Locator,
    FSS_CAN_OFF_txn_Length,
    FSS_CAN_OFF_txn_Data,
)

FSS_SEND_NO_RECEIVER = 2


def fss_create(name):
    return CanController(name)


class CanController:
    # Seconds of simulated time advanced per derived frame.  Every simulator
    # (FMI, SystemC, Rust, Python) has a notion of time; Python has no kernel, so
    # it is invented — a per-frame tick on a local clock.  (Cross-node time sync
    # is a separate, future concern; this just gives the controller a clock it
    # advances when it derives a frame.)
    TICK = 0.001

    def __init__(self, name):
        self.name = name
        self.sim_time = 0.0

    def endpoints(self):
        return [("tx", "in"), ("can_tx", "out")]

    def receive(self, carrier_id, data):
        # Accept BOTH the live and flat tlm::transaction carriers.  In-proc an
        # upstream C++ initiator hands over a LIVE generic payload (data_ptr IS
        # the C++ object); a wire transport delivers the FLAT form.  A Python
        # controller can't take the producer's native fast path (the core::TypeId
        # won't match its runtime), so it reads fields at the meta-described
        # offsets — IDENTICAL for live and flat (the flat form only drops
        # core::TypeId).  Interoperating in-proc via the meta is the whole point.
        if carrier_id not in (FSS_TLM_LIVE_ID, FSS_TLM_FLAT_ID):
            return FSS_SEND_NO_RECEIVER

        locator = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Locator)[0]
        length = struct.unpack_from("<I", data, FSS_TLM_OFF_txn_Length)[0]
        ptr = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Data)[0]
        n = min(length, 8)
        payload = ctypes.string_at(ptr, n) if (ptr and n) else b""

        # Time advances as the controller processes this transmit request.
        self.sim_time += self.TICK

        # Build the can::frame {id u32@0, ide@4, op@5, dlc u16@6, data@8} (inline).
        frame = bytearray(16)
        struct.pack_into("<I", frame, FSS_CAN_OFF_txn_Locator, locator & 0xFFFFFFFF)
        # ide@4 = Standard(0), op@5 = Write(0) — already zero.
        struct.pack_into("<H", frame, FSS_CAN_OFF_txn_Length, length & 0xFFFF)
        frame[FSS_CAN_OFF_txn_Data:FSS_CAN_OFF_txn_Data + n] = payload

        return ("can_tx", FSS_CAN_FLAT_ID, bytes(frame), FSS_CAN_FLAT_META)
