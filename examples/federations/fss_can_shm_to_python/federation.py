#!/usr/bin/env python3
"""fss_can_shm_to_python — cross-language CAN federation over the SHM transport.

Python participates as the RECEIVER. Unlike a C/Rust cdylib it can't be a
dlopen'd artefact, so it joins cross-process: it creates the SHM channel and
registers a Python receive callback as the sink (fss.make_receiver). The C SHM
transport's reader thread then calls that Python callback for each frame — a C
thread invoking Python, with ctypes reacquiring the GIL automatically.

Self-contained via os.fork (mirrors examples/federations/fss_shm_can):
  child  = creator / RECEIVER  : create the channel, set a Python sink, drain.
  parent = attacher / SENDER   : attach, send 16 can::frames.

The receiver checks the standard CAN convention (16 frames, id=0x100,
data[0] cycling 0..15) and prints "PYTHON CAN TARGET PASS" — the ctest oracle.

  usage: federation.py <fss_shm-plugin>
"""
import ctypes as C
import os
import struct
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                 "..", "..", "..", "languages", "python"))
import fss  # noqa: E402

CHANNEL = "pycan"
N_FRAMES = 16
# The can::frame carrier id (known_carriers/can; reproducible via
# tools/fss_compile.py). The SHM transport routes by channel, not by id, and the
# receiver parses the flat layout — so this is carried end-to-end and checked to
# round-trip, but not used for dispatch.
CAN_FRAME_ID = 0xC2BEA46F0B9E3D46


def build_frame(i):
    """A 16-byte can::frame: id u32@0, dlc u16@6, data[0]@8."""
    b = bytearray(16)
    struct.pack_into("<I", b, 0, 0x100)  # txn::Locator (CAN id)
    struct.pack_into("<H", b, 6, 1)      # txn::Length (dlc)
    b[8] = i & 0xFF                      # txn::Data[0]
    return b


def run_receiver(plugin):
    """Child: create the channel, install a Python sink, drain N frames."""
    t = fss.Transport(plugin, "create:" + CHANNEL)

    state = {"count": 0, "last_id": 0, "last_b0": 0, "id_ok": True}

    def on_frame(carrier):
        data = C.string_at(carrier.data_ptr, carrier.data_size)
        if len(data) >= 9:
            state["last_id"] = struct.unpack_from("<I", data, 0)[0]
            state["last_b0"] = data[8]
        if carrier.id != CAN_FRAME_ID:
            state["id_ok"] = False
        state["count"] += 1
        return fss.FSS_SEND_OK

    sink = fss.make_receiver(on_frame)
    t.set_sink(sink)

    # Wait (bounded) for all frames; the reader thread fills `state`.
    for _ in range(2000):
        if state["count"] >= N_FRAMES:
            break
        time.sleep(0.005)

    ok = (state["count"] == N_FRAMES and state["last_id"] == 0x100 and
          state["last_b0"] == N_FRAMES - 1 and state["id_ok"])
    if ok:
        print("PYTHON CAN TARGET PASS: rx=%d last_id=0x%X last_b0=%d" %
              (state["count"], state["last_id"], state["last_b0"]))
    else:
        print("PYTHON CAN TARGET FAIL: rx=%d last_id=0x%X last_b0=%d id_ok=%s" %
              (state["count"], state["last_id"], state["last_b0"], state["id_ok"]),
              file=sys.stderr)
    sys.stdout.flush()

    time.sleep(0.05)   # let the sender finish before we tear down the segment
    t.destroy()
    os._exit(0 if ok else 1)


def run_sender(plugin):
    """Parent: attach (retry while the creator comes up) and send N frames."""
    t = None
    for _ in range(400):
        try:
            t = fss.Transport(plugin, "attach:" + CHANNEL)
            break
        except RuntimeError:
            time.sleep(0.005)
    if t is None:
        print("[FAIL] sender could not attach", file=sys.stderr)
        return 1

    ep = fss.Endpoint()
    rc = t.bind(ep, CHANNEL + "/can_rx")
    if rc != fss.FSS_SEND_OK or not ep.send:
        print("[FAIL] sender bind rc=%d" % rc, file=sys.stderr)
        t.destroy()
        return 1

    for i in range(N_FRAMES):
        b = build_frame(i)
        buf = (C.c_uint8 * 16).from_buffer(b)   # keep `b`/`buf` alive across the send
        c = fss.Carrier(id=CAN_FRAME_ID,
                        data_ptr=C.cast(buf, C.c_void_p), data_size=16,
                        meta_ptr=None, meta_size=0)
        if fss.fss_send(ep, c) != fss.FSS_SEND_OK:
            print("[FAIL] send frame %d" % i, file=sys.stderr)
            t.destroy()
            return 1

    t.destroy()
    return 0


def main():
    if len(sys.argv) != 2:
        print("usage: %s <fss_shm-plugin>" % sys.argv[0], file=sys.stderr)
        return 2

    plugin = sys.argv[1]
    pid = os.fork()
    if pid == 0:
        run_receiver(plugin)   # never returns (os._exit)

    sender_rc = run_sender(plugin)
    _, status = os.waitpid(pid, 0)
    child_ok = os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0
    return 0 if (sender_rc == 0 and child_ok) else 1


if __name__ == "__main__":
    sys.exit(main())
