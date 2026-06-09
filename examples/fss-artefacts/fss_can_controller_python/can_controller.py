"""can_controller.py — faithful CAN controller in Python (python-loader artefact).

The Python counterpart of fss_can_controller_systemc / _rust.  It receives a
round-trip TX register-WRITE on "tx" (flat tlm::transaction) and DERIVES a
can::frame, forwarded one-way on "can_tx".  Two carriers meet here: a TLM txn in,
a can::frame out — a real translate.

A Python controller cannot deref a live C++ generic payload, so it consumes the
FLAT form (FSS_TLM_FLAT_ID).  txn::Data is an fss:local-ptr; in-proc it points at
the initiator's buffer, over a wire the transport re-points it into a scratch
buffer valid for the call — either way ctypes.string_at reads it.

Loader contract: fss_create(name) -> obj; obj.endpoints(); obj.receive(carrier_id,
data) -> a (out_name, carrier_id, data, meta) send-spec to forward.
"""
import ctypes
import struct

from tlm_flat import (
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
    def __init__(self, name):
        self.name = name

    def endpoints(self):
        return [("tx", "in"), ("can_tx", "out")]

    def receive(self, carrier_id, data):
        # Only the flat TLM carrier is consumable by a non-C++ controller.
        if carrier_id != FSS_TLM_FLAT_ID:
            return FSS_SEND_NO_RECEIVER

        locator = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Locator)[0]
        length = struct.unpack_from("<I", data, FSS_TLM_OFF_txn_Length)[0]
        ptr = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Data)[0]
        n = min(length, 8)
        payload = ctypes.string_at(ptr, n) if (ptr and n) else b""

        # Build the can::frame {id u32@0, ide@4, op@5, dlc u16@6, data@8} (inline).
        frame = bytearray(16)
        struct.pack_into("<I", frame, FSS_CAN_OFF_txn_Locator, locator & 0xFFFFFFFF)
        # ide@4 = Standard(0), op@5 = Write(0) — already zero.
        struct.pack_into("<H", frame, FSS_CAN_OFF_txn_Length, length & 0xFFFF)
        frame[FSS_CAN_OFF_txn_Data:FSS_CAN_OFF_txn_Data + n] = payload

        return ("can_tx", FSS_CAN_FLAT_ID, bytes(frame), FSS_CAN_FLAT_META)
