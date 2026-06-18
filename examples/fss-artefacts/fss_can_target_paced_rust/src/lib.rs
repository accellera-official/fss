/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

//! fss_can_target_paced_rust — a TIME-SYNCED Rust CAN device (cdylib artefact).
//!
//! The Rust counterpart of fss_can_target_paced_systemc: the plain Rust CAN rx
//! target plus a windowed INVENTED clock (fss::TimeSync) so it is a first-class
//! federation timing peer — it honours the time::window protocol on `fss/time`
//! against its peer (an SC controller in the cross-language bench), staying
//! within one quantum.  Being the SINK, it also drives teardown: on receiving
//! the expected frames it stops its clock, which sends an open_window (detach) to
//! the controller, cascading the stop upstream.
//!
//!   "can_rx"   inbound — can::frame (flat: id u32@0, dlc u16@6, data[0]@8).
//!   "fss/time" — the binding-provided timing-peer port (TimeSync).
//!
//! Prints "RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15" (the ctest
//! oracle) and the TimeSync skew line.

use fss::{Artefact, Endpoint, Node, TimeSync, Carrier, FSS_SEND_OK};
use std::io::Write;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Arc;

const EXPECT_FRAMES: u32 = 16;

pub struct CanTargetPacedRust {
    // Field order matters: drops run in declaration order, so _ts (stop + join the
    // clock thread) MUST precede node (free the endpoints) — else a peer's in-flight
    // fss/time window races a freed endpoint during teardown.
    _ts: TimeSync,
    node: Node,
}

impl Artefact for CanTargetPacedRust {
    fn create(name: &str) -> Self {
        let nm = if name.is_empty() { "rust-dev" } else { name };
        let ts = TimeSync::new(nm);
        let stop = ts.handle();

        let mut node = Node::new();

        // fss/config: the host pushes "frames" (how many to expect) before
        // SIM_STARTED.  Shared with the receive closure; written once on the host
        // thread before any frame arrives, so Relaxed suffices.
        let expect = Arc::new(AtomicU32::new(EXPECT_FRAMES));
        let expect_cfg = expect.clone();
        node.add_endpoint("fss/config", move |c: &mut Carrier| {
            if let Some(v) = fss::config_get_u64(c, "frames") {
                expect_cfg.store(v as u32, Ordering::Relaxed);
            }
            FSS_SEND_OK
        });

        // rx state owned by the receive closure; `stop` (a TsHandle) lets the sink
        // halt its clock on completion → open_window → teardown cascade.
        let mut count: u32 = 0;
        let mut last_id: u32 = 0;
        let mut last_b0: u8 = 0;
        node.add_endpoint("can_rx", move |c: &mut Carrier| {
            // SAFETY: the carrier is valid for the duration of this call.
            let data = unsafe { c.data() };
            if data.len() >= 9 {
                last_id = u32::from_le_bytes([data[0], data[1], data[2], data[3]]);
                last_b0 = data[8];
            }
            count += 1;
            if count == expect.load(Ordering::Relaxed) {
                println!(
                    "RUST CAN TARGET PASS: rx={count} last_id=0x{last_id:X} last_b0={last_b0}"
                );
                let _ = std::io::stdout().flush();
                stop.signal_stop(); // sink done → detach → cascade teardown
            }
            FSS_SEND_OK
        });

        // One timing peer (the upstream controller), on the standard fss/time port.
        ts.install(&mut node, &[""]);

        CanTargetPacedRust { _ts: ts, node }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanTargetPacedRust);
