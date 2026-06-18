/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

//! fss_can_initiator_paced_rust — time-synced, flow-controlled CAN initiator (cdylib).
//!
//! Rust port of fss_can_initiator_paced_systemc.  Produces 16 frames (CAN id 0x100,
//! payload[0]=frame-index, payload[1..7]=1..7) paced one-per-quantum, with
//! back-pressure via Status readback: if the controller's FIFO is full (Status!=1)
//! the same frame is retried next tick.  Once all 16 are accepted, idles (keeps the
//! clock alive) until the controller detaches, triggering teardown cascade.
//!
//!   "socket"   outbound — flat tlm::transaction WRITE round-trip; bound to ctrl/"tx".
//!   "fss/time" — timing-peer port (TimeSync, one downstream peer = controller).

use fss::{Artefact, Carrier, Endpoint, Node, TimeSync};
use std::ffi::c_void;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Arc;

#[allow(dead_code, non_upper_case_globals)]
mod tlm {
    include!(concat!(env!("FSS_TLM_FLAT_RS")));
}
use tlm::*;

const FRAMES: u32 = 16;
const CAN_ID: u32 = 0x100;
const DLC: u32 = 8;
const GP_BYTES: usize = 72; // covers all field offsets incl. GpOption@64

/// Stable *mut Endpoint promised to outlive the clock thread (Node owns it).
struct SendPtr(*mut Endpoint);
unsafe impl Send for SendPtr {}

pub struct CanInitiatorPacedRust {
    // Field order matters: Rust drops fields in declaration order, and fss_destroy
    // drops this struct.  _ts MUST drop before node so the clock thread is stopped
    // and joined BEFORE the endpoints it (and peers) deliver into are freed —
    // otherwise a peer's in-flight fss/time window races a freed endpoint.
    _ts: TimeSync,
    node: Node,
}

impl Artefact for CanInitiatorPacedRust {
    fn create(name: &str) -> Self {
        let nm = if name.is_empty() { "rust-init" } else { name };
        let mut node = Node::new();
        node.add_outbound("socket");
        let socket = SendPtr(node.endpoint_ptr("socket"));

        // fss/config: the host pushes "frames" before SIM_STARTED.  Shared with the
        // clock thread's on_tick producer; written once on the host thread before
        // the clock starts, so Relaxed ordering suffices.
        let frames = Arc::new(AtomicU32::new(FRAMES));
        let frames_cfg = frames.clone();
        node.add_endpoint("fss/config", move |c: &mut Carrier| {
            if let Some(v) = fss::config_get_u64(c, "frames") {
                frames_cfg.store(v as u32, Ordering::Relaxed);
            }
            fss::FSS_SEND_OK
        });

        let ts = TimeSync::new(nm)
            .stop_on_peer_detach() // controller detach → we stop → cascade
            .on_tick({
                // `sent` is owned by this FnMut (the clock thread is its sole
                // caller); the socket ptr is captured as usize so the closure is Send.
                let socket = socket.0 as usize;
                let frames = frames.clone();
                let mut sent: u32 = 0;
                move |_now_ps: u64| {
                    if sent >= frames.load(Ordering::Relaxed) {
                        return; // idle — keep clock alive until peer detaches
                    }
                    let i = sent;
                    let mut payload = [0u8; 8];
                    payload[0] = (i & 0xFF) as u8; // frame index → last_b0=15 on frame 15
                    for (b, slot) in payload.iter_mut().enumerate().skip(1) {
                        *slot = b as u8;
                    }

                    let mut gp = [0u8; GP_BYTES];
                    gp[FSS_TLM_OFF_txn_Locator..FSS_TLM_OFF_txn_Locator + 8]
                        .copy_from_slice(&(CAN_ID as u64).to_le_bytes());
                    gp[FSS_TLM_OFF_txn_Operation..FSS_TLM_OFF_txn_Operation + 4]
                        .copy_from_slice(&1u32.to_le_bytes()); // Write=1
                    gp[FSS_TLM_OFF_txn_Length..FSS_TLM_OFF_txn_Length + 4]
                        .copy_from_slice(&DLC.to_le_bytes());
                    gp[FSS_TLM_OFF_txn_StreamingWidth..FSS_TLM_OFF_txn_StreamingWidth + 4]
                        .copy_from_slice(&DLC.to_le_bytes());
                    // fss:local-ptr: payload address valid across the synchronous call
                    let pp = payload.as_ptr() as u64;
                    gp[FSS_TLM_OFF_txn_Data..FSS_TLM_OFF_txn_Data + 8]
                        .copy_from_slice(&pp.to_le_bytes());
                    // Clear Status before the round-trip
                    gp[FSS_TLM_OFF_txn_Status..FSS_TLM_OFF_txn_Status + 4]
                        .copy_from_slice(&0i32.to_le_bytes());

                    let mut c = Carrier {
                        id: FSS_TLM_FLAT_ID,
                        data_ptr: gp.as_mut_ptr() as *mut c_void,
                        data_size: GP_BYTES as u64,
                        meta_ptr: FSS_TLM_FLAT_META.as_ptr() as *mut c_void,
                        meta_size: FSS_TLM_FLAT_META.len() as u64,
                    };
                    unsafe {
                        fss::send_on(socket as *mut Endpoint, &mut c);
                    }
                    // Read Status written back by the in-proc controller
                    let status = i32::from_le_bytes(
                        gp[FSS_TLM_OFF_txn_Status..FSS_TLM_OFF_txn_Status + 4]
                            .try_into()
                            .unwrap(),
                    );
                    if status == 1 {
                        sent += 1; // accepted
                    }
                    // else: full → retry same frame next tick
                }
            });

        // One timing peer: the downstream controller on fss/time.
        ts.install(&mut node, &[""]);

        CanInitiatorPacedRust { _ts: ts, node }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanInitiatorPacedRust);
