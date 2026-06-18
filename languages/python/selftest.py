#!/usr/bin/env python3
# This file is part of fss
# Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
# Author: Mark Burton
#
# SPDX-License-Identifier: BSD-3-Clause

"""Self-test for the Python FSS binding.

Two checks:
  1. ABI layout — the ctypes structs match the C sizes exactly.
  2. Real interop — drive the in-proc transport plugin and the fss_minimal_echo
     artefact (both genuine FSS .so/.dylib modules) entirely from Python:
     open the echo node, bind a local endpoint to it, send a 1-byte carrier,
     and confirm the echo artefact incremented the byte IN PLACE.

This is interop, not a loopback: Python is the host, the transport and artefact
are the real C modules the other examples use.

  usage: selftest.py <inproc-plugin> <fss_minimal_echo-module>
"""
import ctypes as C
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fss  # noqa: E402


def check_layout():
    assert C.sizeof(fss.Carrier) == 40, C.sizeof(fss.Carrier)
    assert C.sizeof(fss.Endpoint) == 32, C.sizeof(fss.Endpoint)
    print("[ok] ABI layout: Carrier=40 Endpoint=32")


def check_interop(inproc_path, echo_path):
    t = fss.Transport(inproc_path)  # inproc takes no config
    node = t.open("echo=" + echo_path)
    if not node:
        raise RuntimeError("open echo node failed")

    ep = fss.Endpoint()  # local endpoint; bind installs send/send_ctx
    rc = t.bind(ep, "echo/in")
    if rc != fss.FSS_SEND_OK or not ep.send:
        raise RuntimeError("bind echo/in failed (rc=%d)" % rc)

    buf = (C.c_uint8 * 1)(10)
    c = fss.Carrier(
        id=0,
        data_ptr=C.cast(buf, C.c_void_p),
        data_size=1,
        meta_ptr=None,
        meta_size=0,
    )
    rc = fss.fss_send(ep, c)  # echo: 10 -> 11, in place
    if rc != fss.FSS_SEND_OK:
        raise RuntimeError("send returned %d" % rc)
    if buf[0] != 11:
        raise RuntimeError("echo did not mutate: got %d, want 11" % buf[0])

    t.close(node)
    t.destroy()
    print("[ok] interop: Python host drove inproc + fss_minimal_echo (10 -> 11)")


def main():
    check_layout()
    if len(sys.argv) == 3:
        check_interop(sys.argv[1], sys.argv[2])
    else:
        print("[skip] interop — pass <inproc-plugin> <echo-module> to run it")
    print("PASS")


if __name__ == "__main__":
    main()
