# This file is part of fss
# Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
# Author: Mark Burton
#
# SPDX-License-Identifier: BSD-3-Clause

"""can_controller_queued.py — TIME-SYNCED queued CAN relay (python-loader artefact).

The Python counterpart of fss_can_controller_queued_systemc: a bounded TX FIFO
(cap 4) filled by receive() and drained every 10 quanta in tick().  Two carriers
meet here: flat/live tlm::transaction in, can::frame out.

READ polls (from an SC initiator) write the free-slot count into the payload
pointer and set txn::Status=Ok in the carrier itself.  The loader hands receive()
a WRITABLE memoryview over the in-proc gp, so the ack is just a struct.pack_into
into `data` (the analogue of the Rust controller's c.data_mut()).  A Python/Rust
initiator paces instead of polling, so it never needs the status.

Has tick() → loader gives it stop-on-detach (no done() needed; device detach
cascades: device → controller → initiator teardown).
"""
import ctypes
import struct

from tlm_flat import (
    FSS_TLM_LIVE_ID,
    FSS_TLM_FLAT_ID,
    FSS_TLM_OFF_txn_Locator,
    FSS_TLM_OFF_txn_Length,
    FSS_TLM_OFF_txn_Operation,
    FSS_TLM_OFF_txn_Data,
    FSS_TLM_OFF_txn_Status,
)
from can_flat import (
    FSS_CAN_FLAT_ID,
    FSS_CAN_FLAT_META,
    FSS_CAN_OFF_txn_Locator,
    FSS_CAN_OFF_txn_Length,
    FSS_CAN_OFF_txn_Data,
)

FSS_SEND_OK = 0
FSS_SEND_NO_RECEIVER = 2
FSS_TLM_STATUS_OK = 1   # tlm::Status::Ok (TLM_OK_RESPONSE = 1)
CAP = 4
DRAIN_EVERY = 10   # quanta between drain ticks (= 10 µs, matching SC model)


def fss_create(name):
    return CanControllerQueued(name)


class CanControllerQueued:
    def __init__(self, name):
        self.name = name
        self._fifo = []   # list used as queue; no lock needed (GIL + cooperative)
        self._ticks = 0

    def endpoints(self):
        return [("tx", "in"), ("can_tx", "out")]

    def receive(self, carrier_id, data):
        if carrier_id not in (FSS_TLM_LIVE_ID, FSS_TLM_FLAT_ID):
            return FSS_SEND_NO_RECEIVER

        op = struct.unpack_from("<I", data, FSS_TLM_OFF_txn_Operation)[0]

        if op == 0:  # READ — SC initiator polling free space
            free = CAP - len(self._fifo)
            ptr = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Data)[0]
            if ptr:
                ctypes.memmove(ptr, struct.pack("<I", free), 4)
            # Ack OK so the poller trusts the free count (else it reads 0 = full).
            struct.pack_into("<i", data, FSS_TLM_OFF_txn_Status, FSS_TLM_STATUS_OK)
            return FSS_SEND_OK

        # WRITE — enqueue a derived can::frame.
        if len(self._fifo) >= CAP:
            struct.pack_into("<i", data, FSS_TLM_OFF_txn_Status, 0)  # full → not-Ok
            return FSS_SEND_OK   # paced producers won't hit this

        locator = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Locator)[0]
        length = struct.unpack_from("<I", data, FSS_TLM_OFF_txn_Length)[0]
        ptr = struct.unpack_from("<Q", data, FSS_TLM_OFF_txn_Data)[0]
        n = min(length, 8)
        payload = ctypes.string_at(ptr, n) if (ptr and n) else b""

        # Build the 16-byte can::frame {id@0, ide@4, op@5, dlc@6, data@8}.
        frame = bytearray(16)
        struct.pack_into("<I", frame, FSS_CAN_OFF_txn_Locator, locator & 0xFFFFFFFF)
        # ide@4 = Standard(0), op@5 = Write(0) — already zero.
        struct.pack_into("<H", frame, FSS_CAN_OFF_txn_Length, length & 0xFFFF)
        frame[FSS_CAN_OFF_txn_Data:FSS_CAN_OFF_txn_Data + n] = payload
        self._fifo.append(bytes(frame))
        struct.pack_into("<i", data, FSS_TLM_OFF_txn_Status, FSS_TLM_STATUS_OK)  # ack
        return FSS_SEND_OK

    def tick(self, now_ps):
        self._ticks += 1
        if self._ticks % DRAIN_EVERY == 0 and self._fifo:
            frame = self._fifo.pop(0)
            return [("can_tx", FSS_CAN_FLAT_ID, frame, FSS_CAN_FLAT_META)]
        return []
