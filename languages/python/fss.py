# This file is part of fss
# Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
# Author: Mark Burton
#
# SPDX-License-Identifier: BSD-3-Clause

"""fss — Python language binding for the Federated Simulation Standard.

The carrier-agnostic glue that lets Python speak the reference C ABI
(``abi/include/fss/*.h``) via ``ctypes``. A Python interpreter is not itself a
``cdylib``, so it is not directly ``dlopen``-able; via this binding Python
participates as either:

* a **host/driver**: load a transport plugin (.so/.dylib), create it, and use
  its vtable (open / get_endpoint / bind / send_to) to drive carriers — the
  Python analogue of ``examples/tools/fss_load_probe``; or
* a **receiver process**: register a Python ``receive`` callback as an endpoint
  sink (e.g. the SHM transport's ``fss_shm_set_sink``) and consume carriers
  cross-process.

(A Python *model* can also be a fully ``dlopen``'d artefact — see
``languages/python-loader``, a C cdylib that embeds CPython and bridges a ``.py``
model's endpoints, so a transport's ``open()`` instantiates it like any other.)

It is a language binding, not a carrier binding: it knows nothing about any
particular carrier. Carrier-specific parsing lives in the model/example.
"""

import ctypes as C

# Transport status codes (abi/include/fss/transport_abi.h).
FSS_SEND_OK = 0
FSS_SEND_UNBOUND = 1
FSS_SEND_NO_RECEIVER = 2


class Carrier(C.Structure):
    """Mirror of fss_carrier_t (strict 40-byte layout)."""
    _fields_ = [
        ("id", C.c_uint64),
        ("data_ptr", C.c_void_p),
        ("data_size", C.c_uint64),
        ("meta_ptr", C.c_void_p),
        ("meta_size", C.c_uint64),
    ]


# Delivery callback — both inbound (receive) and outbound (send): fss_carrier_fn.
CARRIER_FN = C.CFUNCTYPE(C.c_int, C.c_void_p, C.POINTER(Carrier))


class Endpoint(C.Structure):
    """Mirror of fss_endpoint_t (32-byte layout)."""
    _fields_ = [
        ("self", C.c_void_p),
        ("receive", CARRIER_FN),
        ("send", CARRIER_FN),
        ("send_ctx", C.c_void_p),
    ]


class _Transport(C.Structure):
    """Mirror of fss_transport struct (self + 5 vtable function pointers)."""
    pass


_OPEN_FN = C.CFUNCTYPE(C.c_void_p, C.c_void_p, C.c_char_p)
_CLOSE_FN = C.CFUNCTYPE(None, C.c_void_p, C.c_void_p)
_GET_EP_FN = C.CFUNCTYPE(C.POINTER(Endpoint), C.c_void_p, C.c_void_p, C.c_char_p)
_BIND_FN = C.CFUNCTYPE(C.c_int, C.c_void_p, C.POINTER(Endpoint), C.c_char_p)
_SEND_TO_FN = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_char_p, C.POINTER(Carrier))

_Transport._fields_ = [
    ("self", C.c_void_p),
    ("open", _OPEN_FN),
    ("close", _CLOSE_FN),
    ("get_endpoint", _GET_EP_FN),
    ("bind", _BIND_FN),
    ("send_to", _SEND_TO_FN),
]


def fss_send(ep, carrier):
    """Deliver on a bound endpoint: ep.send(ep.send_ctx, &carrier).

    `ep` is an Endpoint (the local struct the transport bound). Returns the
    peer receive's status, or FSS_SEND_UNBOUND if `send` was never installed.
    """
    if not ep.send:
        return FSS_SEND_UNBOUND
    return ep.send(ep.send_ctx, C.byref(carrier))


class Transport:
    """A loaded transport plugin: dlopen + the factory + the vtable.

    Mirrors how every FSS host uses a transport — resolve the well-known
    factory symbols, create an instance, then call only the vtable.
    """

    def __init__(self, plugin_path, config=None):
        self._lib = C.CDLL(plugin_path)
        self._lib.fss_transport_create.restype = C.POINTER(_Transport)
        self._lib.fss_transport_create.argtypes = [C.c_char_p]
        self._lib.fss_transport_destroy.restype = None
        self._lib.fss_transport_destroy.argtypes = [C.POINTER(_Transport)]
        cfg = config.encode() if isinstance(config, str) else config
        self._tp = self._lib.fss_transport_create(cfg)
        if not self._tp:
            raise RuntimeError("fss_transport_create returned NULL")

    @property
    def _t(self):
        return self._tp.contents

    def open(self, name):
        return self._t.open(self._t.self, name.encode())

    def close(self, node):
        self._t.close(self._t.self, node)

    def get_endpoint(self, node, name):
        return self._t.get_endpoint(self._t.self, node, name.encode())

    def bind(self, local_ep, peer_locator):
        """Install local_ep.send/send_ctx for `peer_locator`. local_ep is an Endpoint."""
        return self._t.bind(self._t.self, C.byref(local_ep), peer_locator.encode())

    def send_to(self, peer_locator, carrier):
        return self._t.send_to(self._t.self, peer_locator.encode(), C.byref(carrier))

    def set_sink(self, endpoint):
        """Register a receive sink (transports that expose fss_shm_set_sink).

        `endpoint` is an Endpoint whose `receive` is a Python callback made with
        make_receiver(); keep it alive for the transport's lifetime.
        """
        fn = self._lib.fss_shm_set_sink
        fn.restype = None
        fn.argtypes = [C.POINTER(_Transport), C.POINTER(Endpoint)]
        fn(self._tp, C.byref(endpoint))

    def destroy(self):
        if self._tp:
            self._lib.fss_transport_destroy(self._tp)
            self._tp = None


# Keep Python receive trampolines alive (ctypes callbacks must outlive the call).
_receivers = []


def make_receiver(py_receive):
    """Build an inbound Endpoint whose `receive` runs `py_receive(carrier)`.

    `py_receive` takes a Carrier and returns an int status. Used as a sink for
    cross-process transports where Python is the receiving peer.
    """
    def _trampoline(_self, cptr):
        if not cptr:
            return FSS_SEND_NO_RECEIVER
        return py_receive(cptr.contents)

    cb = CARRIER_FN(_trampoline)
    _receivers.append(cb)  # prevent GC
    ep = Endpoint()
    ep.self = None
    ep.receive = cb
    ep.send = C.cast(None, CARRIER_FN)
    ep.send_ctx = None
    return ep
