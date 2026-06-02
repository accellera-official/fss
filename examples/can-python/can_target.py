#!/usr/bin/env python3
"""
can_target.py — a clean, FSS-independent CAN *target* model in Python.

No FSS.  This is a standalone CAN-shaped model: it accepts CAN frames and
exposes what it last received, mirroring the observable behaviour of the
FMI `can_target` (LastId / LastByte0 / RxCount).  The four corpus targets
(SystemC, FMI, Python, Rust) present the same CAN shape in their own idiom,
without sharing code — that is what lets an FSS federation wire them
together later.

CAN frame shape (invented, deliberately CAN-like):
    id    : 11-bit / 29-bit identifier (we store a 32-bit int)
    dlc   : data length, 0..8
    data  : up to 8 payload bytes

Run the self-test:
    python3 can_target.py --selftest
"""

from __future__ import annotations

import sys
from dataclasses import dataclass, field


@dataclass
class CanFrame:
    """A single CAN frame."""
    id: int
    data: bytes = b""

    @property
    def dlc(self) -> int:
        return len(self.data)


@dataclass
class CanTarget:
    """Receives CAN frames; exposes the last frame and a running count."""
    last_id: int = 0
    last_byte0: int = 0
    last_dlc: int = 0
    rx_count: int = 0

    def receive(self, frame: CanFrame) -> None:
        self.last_id = frame.id
        self.last_dlc = frame.dlc
        self.last_byte0 = frame.data[0] if frame.data else 0
        self.rx_count += 1


def _selftest() -> int:
    """Feed N frames (id 0x100, first byte = incrementing counter) and check."""
    N = 16
    tgt = CanTarget()
    for i in range(N):
        payload = bytes([i & 0xFF]) + bytes(range(1, 8))  # 8 bytes, byte0 = i
        tgt.receive(CanFrame(id=0x100, data=payload))

    print(f"received={tgt.rx_count} last_id=0x{tgt.last_id:X} last_byte0={tgt.last_byte0}")
    ok = (tgt.rx_count == N
          and tgt.last_id == 0x100
          and tgt.last_byte0 == (N - 1) & 0xFF)
    if ok:
        print(f"[OK] python can_target: {N} CAN frames received")
        return 0
    print("[FAIL] python can_target mismatch")
    return 1


if __name__ == "__main__":
    if "--selftest" in sys.argv[1:]:
        sys.exit(_selftest())
    print(__doc__)
    sys.exit(0)
