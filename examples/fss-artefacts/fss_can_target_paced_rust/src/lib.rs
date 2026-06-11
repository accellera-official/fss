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

const EXPECT_FRAMES: u32 = 16;

pub struct CanTargetPacedRust {
    node: Node,
    // The clock is held so its Drop stops + joins the clock thread on fss_destroy.
    _ts: TimeSync,
}

impl Artefact for CanTargetPacedRust {
    fn create(name: &str) -> Self {
        let nm = if name.is_empty() { "rust-dev" } else { name };
        let ts = TimeSync::new(nm);
        let stop = ts.handle();

        let mut node = Node::new();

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
            if count == EXPECT_FRAMES {
                if last_id == 0x100 && last_b0 == 15 {
                    println!("RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15");
                    let _ = std::io::stdout().flush();
                }
                stop.signal_stop(); // sink done → detach → cascade teardown
            }
            FSS_SEND_OK
        });

        // One timing peer (the upstream controller), on the standard fss/time port.
        ts.install(&mut node, &[""]);

        CanTargetPacedRust { node, _ts: ts }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanTargetPacedRust);
