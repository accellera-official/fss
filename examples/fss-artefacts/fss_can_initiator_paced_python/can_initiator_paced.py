# This file is part of fss
# Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
# Author: Mark Burton
#
# SPDX-License-Identifier: BSD-3-Clause

"""can_initiator_paced.py — TIME-SYNCED paced CAN source (python-loader artefact).

The Python counterpart of fss_can_initiator_paced_systemc: a kernel-less producer
that emits 16 CAN TX register-WRITEs on "socket", one every 12 quanta (12 µs).
Back-pressure is pacing — the producer is SLOWER than the controller's 10-quantum
drain, so the FIFO (cap 4) never overflows and all 16 frames are delivered.

Loader contract (tick extension): tick(now_ps) is called once per quantum (1 µs)
by the loader's clock thread.  Returns an iterable of send-specs
(out_name, carrier_id, data, meta) — same tuple shape as start().  Has tick() →
loader gives it stop-on-detach (no done() needed; the controller's detach stops us).
"""
import ctypes
import json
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

CAN_ID = 0x100
DLC = 8
GP_BYTES = 72          # covers every flat field offset (highest is tlm::GpOption@64)
PAYLOAD_OFF = GP_BYTES  # payload appended right after the GP fields
DEFAULT_FRAMES = 16
DEFAULT_PRODUCE_EVERY = 12   # quanta between frames (strictly > drain's 10 → no overflow)


def fss_create(name):
    return CanInitiatorPaced(name)


class CanInitiatorPaced:
    def __init__(self, name):
        self.name = name
        self._ticks = 0
        self._sent = 0
        self._keep = []   # keep ctypes buffers alive (Data is a self-pointer)
        self._frames = DEFAULT_FRAMES
        self._produce_every = DEFAULT_PRODUCE_EVERY

    def endpoints(self):
        return [("socket", "out")]

    def config(self, s):
        # fss/config JSON pushed before SIM_STARTED: "frames" = total frames to
        # emit; "period_us" = send period in µs (== quanta between frames, 1 µs/quantum).
        cfg = json.loads(s)
        if "frames" in cfg:
            self._frames = int(cfg["frames"])
        if cfg.get("period_us", 0) > 0:
            self._produce_every = int(cfg["period_us"])

    def tick(self, now_ps):
        self._ticks += 1
        if self._ticks % self._produce_every != 0 or self._sent >= self._frames:
            return []

        i = self._sent
        buf = (ctypes.c_uint8 * (GP_BYTES + 8))()
        addr = ctypes.addressof(buf)
        struct.pack_into("<Q", buf, FSS_TLM_OFF_txn_Locator, CAN_ID)
        struct.pack_into("<I", buf, FSS_TLM_OFF_txn_Operation, 1)  # Write
        struct.pack_into("<I", buf, FSS_TLM_OFF_txn_Length, DLC)
        struct.pack_into("<I", buf, FSS_TLM_OFF_txn_StreamingWidth, DLC)
        # Payload: byte0 = frame index, bytes 1..7 = 1..7 (matches can_initiator.py).
        buf[PAYLOAD_OFF] = i & 0xFF
        for b in range(1, 8):
            buf[PAYLOAD_OFF + b] = b
        # txn::Data (fss:local-ptr) → payload within this same buffer.
        struct.pack_into("<Q", buf, FSS_TLM_OFF_txn_Data, addr + PAYLOAD_OFF)
        self._keep.append(buf)
        self._sent += 1
        return [("socket", FSS_TLM_FLAT_ID, buf, FSS_TLM_FLAT_META)]
