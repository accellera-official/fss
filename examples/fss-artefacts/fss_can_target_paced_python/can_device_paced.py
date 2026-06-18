# This file is part of fss
# Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
# Author: Mark Burton
#
# SPDX-License-Identifier: BSD-3-Clause

"""can_device_paced.py — a TIME-SYNCED Python CAN device (python-loader artefact).

The Python counterpart of fss_can_target_paced_{systemc,rust}: the plain Python
CAN rx target plus participation in time-sync.  The loader owns the invented
clock (a C thread honouring the time::window protocol on fss/time) — engaged when
the host binds the node's fss/time port, which the loader allocates on demand;
the model declares nothing for it.  This model only adds a done() the loader polls
after each inbound frame.  Being the SINK, done() drives teardown: once all
expected frames have arrived the loader stops the clock, which sends an
open_window (detach) to the controller, cascading the federation stop.

Contract addition over the plain device:
  device.done() -> bool   # sink completion (polled by the loader after receive)
"""
import json
import struct

FSS_SEND_OK = 0
DEFAULT_EXPECT_FRAMES = 16


def fss_create(name):
    return CanDevicePaced(name)


class CanDevicePaced:
    def __init__(self, name):
        self.name = name
        self.rx = 0
        self.last_id = 0
        self.last_b0 = 0
        self._expect = DEFAULT_EXPECT_FRAMES

    # No endpoints() → the loader defaults to a single inbound "can_rx".  The
    # fss/time timing port is allocated by the loader when the host binds it.

    def config(self, s):
        # fss/config JSON pushed before SIM_STARTED: "frames" = the count this
        # sink expects before signalling done().
        cfg = json.loads(s)
        if "frames" in cfg:
            self._expect = int(cfg["frames"])

    def receive(self, carrier_id, data):
        if len(data) >= 9:
            self.last_id = struct.unpack_from("<I", data, 0)[0]
            self.last_b0 = data[8]
        self.rx += 1
        return FSS_SEND_OK

    def done(self):
        # Sink complete → the loader stops the clock → detach → teardown cascade.
        return self.rx >= self._expect

    def report(self):
        print("PYTHON CAN TARGET PASS: rx={} last_id=0x{:X} last_b0={}".format(
            self.rx, self.last_id, self.last_b0), flush=True)
