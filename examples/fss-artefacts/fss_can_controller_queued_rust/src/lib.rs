/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

//! fss_can_controller_queued_rust — time-synced CAN controller with a bounded TX FIFO (cdylib).
//!
//! Rust port of fss_can_controller_queued_systemc.  Accepts flat/live tlm::transaction
//! WRITEs on "tx"; enqueues derived can::frames (cap QUEUE_CAP=4) or writes Status=0
//! (full, back-pressure) for the initiator to retry.  Drains the FIFO on its own
//! clock at DRAIN_INTERVAL=10 quanta (10µs) via TimeSync::on_tick; emits can::frames
//! one-way on "can_tx".  Two timing peers: upstream initiator (fss/time) and
//! downstream device (fss/time/dev).
//!
//!   "tx"         inbound  — flat/live tlm::transaction WRITE round-trip.
//!   "can_tx"     outbound — can::frame (one-way); bound to dev/"can_rx".
//!   "fss/time"   — upstream timing peer (initiator).
//!   "fss/time/dev" — downstream timing peer (device).

use fss::{Artefact, Carrier, Endpoint, Node, TimeSync, FSS_SEND_NO_RECEIVER, FSS_SEND_OK};
use std::collections::VecDeque;
use std::ffi::c_void;
use std::sync::{Arc, Mutex};

#[allow(dead_code, non_upper_case_globals)]
mod tlm {
    include!(concat!(env!("FSS_TLM_FLAT_RS")));
}
#[allow(dead_code, non_upper_case_globals)]
mod can {
    include!(concat!(env!("FSS_CAN_FLAT_RS")));
}

const QUEUE_CAP: usize = 4;
const DRAIN_INTERVAL: u64 = 10; // quanta between drain steps (10µs at 1µs/quantum)

/// Stable *mut Endpoint promised to outlive the clock thread.
struct SendPtr(*mut Endpoint);
unsafe impl Send for SendPtr {}

pub struct CanControllerQueuedRust {
    // Field order matters: drops run in declaration order, so _ts (stop + join the
    // clock thread) MUST precede node (free the endpoints) — else a peer's in-flight
    // fss/time window races a freed endpoint during teardown.
    _ts: TimeSync,
    node: Node,
}

impl Artefact for CanControllerQueuedRust {
    fn create(name: &str) -> Self {
        let nm = if name.is_empty() { "rust-ctrl" } else { name };
        let mut node = Node::new();
        node.add_outbound("can_tx");
        let can_tx = SendPtr(node.endpoint_ptr("can_tx"));

        // FIFO shared between the tx-receive closure (producer's send thread) and
        // the on_tick drain closure (clock thread).
        let fifo: Arc<Mutex<VecDeque<[u8; 16]>>> = Arc::new(Mutex::new(VecDeque::new()));
        let fifo_rx = fifo.clone();

        // "tx" inbound: accept tlm WRITE; enqueue a derived can::frame or back-pressure.
        node.add_endpoint("tx", move |c: &mut Carrier| {
            if c.id != tlm::FSS_TLM_FLAT_ID && c.id != tlm::FSS_TLM_LIVE_ID {
                return FSS_SEND_NO_RECEIVER;
            }
            let data = unsafe { c.data_mut() };
            if data.len() < tlm::FSS_TLM_OFF_txn_Status + 4 {
                return FSS_SEND_NO_RECEIVER;
            }

            // In-band back-pressure, two protocols on the same socket:
            //   READ (Operation=0)  → report free FIFO slots (an SC initiator polls
            //                         this and only WRITEs when there is room);
            //   WRITE (Operation=1) → enqueue, or Status=0 if full (a Rust initiator
            //                         retries on the not-Ok status).
            let op = i32::from_le_bytes(
                data[tlm::FSS_TLM_OFF_txn_Operation..tlm::FSS_TLM_OFF_txn_Operation + 4]
                    .try_into()
                    .unwrap(),
            );
            if op == 0 {
                let free = (QUEUE_CAP - fifo_rx.lock().unwrap().len()) as u32;
                // The free-slots count goes to the address in txn::Data (the
                // initiator's poll buffer), exactly as the SC controller writes it.
                let pptr = u64::from_le_bytes(
                    data[tlm::FSS_TLM_OFF_txn_Data..tlm::FSS_TLM_OFF_txn_Data + 8]
                        .try_into()
                        .unwrap(),
                ) as *mut u8;
                if !pptr.is_null() {
                    // SAFETY: pptr is the in-proc initiator's 4-byte poll buffer.
                    unsafe { std::ptr::copy_nonoverlapping(free.to_le_bytes().as_ptr(), pptr, 4) };
                }
                data[tlm::FSS_TLM_OFF_txn_Status..tlm::FSS_TLM_OFF_txn_Status + 4]
                    .copy_from_slice(&1i32.to_le_bytes());
                return FSS_SEND_OK;
            }

            {
                let mut q = fifo_rx.lock().unwrap();
                if q.len() >= QUEUE_CAP {
                    // Full: write Status=0 (back-pressure); initiator retries next tick.
                    data[tlm::FSS_TLM_OFF_txn_Status..tlm::FSS_TLM_OFF_txn_Status + 4]
                        .copy_from_slice(&0i32.to_le_bytes());
                    return FSS_SEND_OK;
                }

                let id = u32::from_le_bytes(
                    data[tlm::FSS_TLM_OFF_txn_Locator..tlm::FSS_TLM_OFF_txn_Locator + 4]
                        .try_into()
                        .unwrap(),
                );
                let dlc = u32::from_le_bytes(
                    data[tlm::FSS_TLM_OFF_txn_Length..tlm::FSS_TLM_OFF_txn_Length + 4]
                        .try_into()
                        .unwrap(),
                );
                let pptr = u64::from_le_bytes(
                    data[tlm::FSS_TLM_OFF_txn_Data..tlm::FSS_TLM_OFF_txn_Data + 8]
                        .try_into()
                        .unwrap(),
                ) as *const u8;
                let n = dlc.min(8) as usize;

                let mut frame = [0u8; 16];
                frame[can::FSS_CAN_OFF_txn_Locator..can::FSS_CAN_OFF_txn_Locator + 4]
                    .copy_from_slice(&id.to_le_bytes());
                frame[can::FSS_CAN_OFF_can_Ide] = 0; // Standard
                frame[can::FSS_CAN_OFF_txn_Operation] = 0; // Write
                frame[can::FSS_CAN_OFF_txn_Length..can::FSS_CAN_OFF_txn_Length + 2]
                    .copy_from_slice(&(dlc as u16).to_le_bytes());
                if !pptr.is_null() && n > 0 {
                    // SAFETY: pptr is the in-proc initiator's payload, valid for this call.
                    let payload = unsafe { std::slice::from_raw_parts(pptr, n) };
                    frame[can::FSS_CAN_OFF_txn_Data..can::FSS_CAN_OFF_txn_Data + n]
                        .copy_from_slice(payload);
                }
                q.push_back(frame);
            }
            // Accepted: Status=1
            data[tlm::FSS_TLM_OFF_txn_Status..tlm::FSS_TLM_OFF_txn_Status + 4]
                .copy_from_slice(&1i32.to_le_bytes());
            FSS_SEND_OK
        });

        // Drain closure: runs on the clock thread every DRAIN_INTERVAL quanta.
        let ts = TimeSync::new(nm)
            .stop_on_peer_detach() // device detach → relay stops → opens window upstream
            .on_tick({
                let fifo_drain = fifo.clone();
                let can_tx = can_tx.0 as usize; // as usize so the closure is Send
                let mut tick_count: u64 = 0;
                move |_now_ps: u64| {
                    tick_count += 1;
                    if tick_count % DRAIN_INTERVAL != 0 {
                        return;
                    }
                    let frame_opt = {
                        let mut q = fifo_drain.lock().unwrap();
                        q.pop_front()
                    };
                    if let Some(mut frame) = frame_opt {
                        let mut fc = Carrier {
                            id: can::FSS_CAN_FLAT_ID,
                            data_ptr: frame.as_mut_ptr() as *mut c_void,
                            data_size: frame.len() as u64,
                            meta_ptr: can::FSS_CAN_FLAT_META.as_ptr() as *mut c_void,
                            meta_size: can::FSS_CAN_FLAT_META.len() as u64,
                        };
                        unsafe {
                            fss::send_on(can_tx as *mut Endpoint, &mut fc);
                        }
                    }
                }
            });

        // Two timing peers: upstream initiator ("" = fss/time), downstream device ("dev").
        ts.install(&mut node, &["", "dev"]);

        CanControllerQueuedRust { _ts: ts, node }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanControllerQueuedRust);
