"""can_device.py — the Python member of the CAN-target corpus.

Loaded by the python-loader (languages/python-loader) so it runs as a dlopen'd
FSS artefact, the same shape as the C/Rust/SystemC/FMI CAN targets.  It parses
the flat can::frame bytes directly (no meta needed, like the Rust target):
id u32@0, dlc u16@6, data[0]@8.

Contract expected by the loader:
  fss_create(name)               -> device object
  device.receive(carrier_id, data) -> int status (0 = FSS_SEND_OK)
  device.report()                -> optional teardown summary
(no endpoints() → the loader defaults to a single inbound "can_rx".)
"""
import struct

FSS_SEND_OK = 0


def fss_create(name):
    return CanDevice(name)


class CanDevice:
    def __init__(self, name):
        self.name = name
        self.rx = 0
        self.last_id = 0
        self.last_b0 = 0

    def receive(self, carrier_id, data):
        if len(data) >= 9:
            self.last_id = struct.unpack_from("<I", data, 0)[0]
            self.last_b0 = data[8]
        self.rx += 1
        return FSS_SEND_OK

    def report(self):
        print("PYTHON CAN TARGET PASS: rx={} last_id=0x{:X} last_b0={}".format(
            self.rx, self.last_id, self.last_b0), flush=True)
