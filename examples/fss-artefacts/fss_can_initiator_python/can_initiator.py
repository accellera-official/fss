"""can_initiator.py — faithful CAN initiator in Python (python-loader artefact).

The Python counterpart of fss_can_initiator_systemc / _rust.  On Started it emits
N CAN TX requests as flat tlm::transaction register-WRITEs on its outbound
endpoint "socket" — a CPU writing a CAN controller's transmit register.  The
controller derives the can::frame.

A non-C++ initiator cannot build a live C++ generic payload, so it authors the
FLAT wire form directly (FSS_TLM_FLAT_*, generated from transaction.jsonnet).
txn::Data is an fss:local-ptr, so the payload is appended to the same ctypes
buffer and Data holds its address; the buffer is kept alive past the send (an
in-proc peer derefs it; a wire transport inlines it).

Loader contract: fss_create(name) -> obj; obj.endpoints(); obj.start() ->
iterable of (out_name, carrier_id, data, meta) send-specs (fired on Started).
"""
import ctypes
import struct

from tlm_flat import (
    FSS_TLM_FLAT_ID,
    FSS_TLM_FLAT_META,
    FSS_TLM_OFF_txn_Locator,
    FSS_TLM_OFF_txn_Operation,
    FSS_TLM_OFF_txn_Length,
    FSS_TLM_OFF_txn_Data,
    FSS_TLM_OFF_txn_StreamingWidth,
)

FRAMES = 16
CAN_ID = 0x100
DLC = 8
GP_BYTES = 72          # covers every flat field offset (highest is tlm::GpOption@64)
PAYLOAD_OFF = GP_BYTES  # payload appended right after the GP fields


def fss_create(name):
    return CanInitiator(name)


class CanInitiator:
    def __init__(self, name):
        self.name = name
        self._keep = []  # keep the ctypes buffers alive (Data is a self-pointer)

    def endpoints(self):
        return [("socket", "out")]

    def start(self):
        specs = []
        for i in range(FRAMES):
            buf = (ctypes.c_uint8 * (GP_BYTES + 8))()
            addr = ctypes.addressof(buf)
            struct.pack_into("<Q", buf, FSS_TLM_OFF_txn_Locator, CAN_ID)
            struct.pack_into("<I", buf, FSS_TLM_OFF_txn_Operation, 1)  # Write
            struct.pack_into("<I", buf, FSS_TLM_OFF_txn_Length, DLC)
            struct.pack_into("<I", buf, FSS_TLM_OFF_txn_StreamingWidth, DLC)
            # Payload: byte0 = frame index, bytes 1..8 = 1..7 (matches the SC model).
            buf[PAYLOAD_OFF] = i & 0xFF
            for b in range(1, 8):
                buf[PAYLOAD_OFF + b] = b
            # txn::Data (fss:local-ptr) → the payload within this same buffer.
            struct.pack_into("<Q", buf, FSS_TLM_OFF_txn_Data, addr + PAYLOAD_OFF)
            self._keep.append(buf)
            # Pass the live ctypes buffer (it supports the buffer protocol) so its
            # address — and thus the embedded self-pointer — is what the peer sees.
            specs.append(("socket", FSS_TLM_FLAT_ID, buf, FSS_TLM_FLAT_META))
        return specs
