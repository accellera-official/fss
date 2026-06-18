/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * inproc.h — in-process FSS transport plugin.
 *
 * This is a loadable transport PLUGIN: it exports the well-known factory
 * symbols `fss_transport_create` / `fss_transport_destroy` (declared in
 * fss/transport_abi.h), which the host resolves after dlopening this module.
 * The host does not link or include this transport — it is selected at deploy
 * time by path.  There is no inproc-specific public API; this header exists
 * only to document the module.
 *
 * Implements the normative fss_transport_t vtable (fss/transport_abi.h):
 *   open("<node>=<dll-path>")  — dlopen + instantiate an artefact as <node>
 *   close(node)                — destroy it, dlclose its dll
 *   get_endpoint(node, name)   — resolve a named endpoint on a node
 *   bind(local, "<node>/<ep>") — install local's outbound channel to the peer
 *   send_to("<node>/<ep>", c)  — one-shot resolve + deliver
 *
 * Holds a registry of opened nodes, so one transport federates many
 * artefacts; bind/send_to route by the "<node>/<endpoint>" locator.
 */
#ifndef FSS_INPROC_H
#define FSS_INPROC_H

#include "fss/transport_abi.h"   /* fss_transport_create / fss_transport_destroy */

#endif
