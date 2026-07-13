/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * fss/runtime/control_protocol.h — the orchestrator<->agent control language.
 *
 *  ============================  NON-NORMATIVE  ============================
 *  This is NOT an FSS standard carrier and NOT part of any FSS ABI.  It is
 *  the PRIVATE instruction vocabulary a particular orchestrator/agent pair
 *  agree on to realise a topology: which nodes to construct, which channels
 *  to serve/attach, when to arm and tear down.  The FSS standard fixes WHAT
 *  a federation looks like (endpoints, carriers, transports); HOW an
 *  orchestrator drives agents to build one is deployment business.  A
 *  different runtime may use a completely different control language.  The
 *  carrier that ferries these instructions deliberately carries meta_ptr =
 *  NULL (zero atoms): it is a raw byte pipe, not a described FSS carrier.
 *  ========================================================================
 *
 * The instruction rides a round-trip channel: the orchestrator sends an
 * fss_ctrl_instr in a carrier's data region, the agent interprets it and
 * writes `status` back in place, and the round-trip returns the mutated
 * struct.  It is capped at 256 B (the shm round-trip slot); a long dll path
 * must fit arg1 (FLAGGED: real deployments need a larger control MTU or
 * fragmentation).
 */
#ifndef FSS_RUNTIME_CONTROL_PROTOCOL_H
#define FSS_RUNTIME_CONTROL_PROTOCOL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The carrier id the control instruction rides under.  A made-up private id
 * (NOT registered in any FSS carrier registry); the carrier's meta_ptr is
 * NULL, so nothing walks it as a described FSS carrier. */
#define FSS_CTRL_CARRIER_ID 0xC0FFEE01u

/* Opcodes.  Each is interpreted by the agent against its own state; the
 * orchestrator holds the plan and drives the sequence. */
enum {
    FSS_OP_PING      = 0,
    FSS_OP_CONSTRUCT = 1,   /* arg0=node name, arg1=model locator (dll path) */
    FSS_OP_SERVER    = 2,   /* inbound channel: create[-rr] arg1, set_sink -> arg0 (node/ep) */
    FSS_OP_CLIENT    = 3,   /* outbound channel: attach[-rr] arg1, bind arg0 (node/ep) -> arg1/arg2 */
    FSS_OP_ARM       = 4,   /* local_sim(arg0 node/ep, SIM_BOUND) */
    FSS_OP_BIND      = 5,   /* in-process edge INSIDE the agent: arg0 (node/ep) .send -> arg1 (node/ep) */
    FSS_OP_STOP      = 6,   /* a non-counting agent's teardown trigger (orchestrator-driven) */
    FSS_OP_DONE      = 9,   /* wiring complete: the agent arms, runs, waits, tears down */
};

/* Per-op flags. */
enum {
    FSS_CFLAG_COUNT    = 1u,   /* OP_SERVER/OP_BIND: wrap the sink with the frame-count oracle */
    FSS_CFLAG_OPTIONAL = 2u,   /* OP_CLIENT: skip (status ok) if the local endpoint is absent */
    FSS_CFLAG_ZENOH    = 4u,   /* OP_SERVER/OP_CLIENT: this channel rides zenoh, not shm */
};

/* One control instruction.  16 + 64 + 128 + 48 = 256 == the shm slot cap. */
typedef struct {
    uint32_t op;
    uint32_t status;      /* written back by the agent: 0 = ok */
    uint32_t roundtrip;   /* SERVER/CLIENT: create-rr/attach-rr vs create/attach */
    uint32_t flags;       /* FSS_CFLAG_* */
    char     arg0[64];    /* node name, or node/ep */
    char     arg1[128];   /* model locator (dll path), or channel name */
    char     arg2[48];    /* CLIENT: peer endpoint name (the bind locator's ep) */
} fss_ctrl_instr;

#ifdef __cplusplus
}
#endif
#endif
