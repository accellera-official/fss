//! fss_can_target_rust — FSS artefact: CAN rx target (cdylib).
//!
//! Exposes one endpoint "can_rx" that receives can::frame carriers (16-byte
//! layout per frame.jsonnet):
//!   @0  u32  id (txn::Locator / CAN identifier, little-endian)
//!   @4  u8   ide (can::Ide)
//!   @5  u8   op  (txn::Operation)
//!   @6  u16  dlc (txn::Length, little-endian)
//!   @8  [8]  data (txn::Data)
//!
//! After seeing 16 frames with id=0x100 and data[0] cycling 0..15, prints:
//!   RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15
//! This is the PASS_REGULAR_EXPRESSION the ctest checks.

use fss::{Artefact, Carrier, Endpoint, Node, FSS_SEND_OK};
use std::io::Write;

struct CanRxState {
    count: u32,
    last_id: u32,
    last_b0: u8,
}

pub struct CanTargetRust {
    node: Node,
}

impl Artefact for CanTargetRust {
    fn create(_name: &str) -> Self {
        let mut node = Node::new();

        // The rx state is owned by the receive closure (captured by move). The
        // closure is FnMut, so it mutates its own state across calls; it lives
        // as long as the Node (freed in fss_destroy). No raw pointers, no leak.
        let mut state = CanRxState { count: 0, last_id: 0, last_b0: 0 };

        node.add_endpoint("can_rx", move |c: &mut Carrier| {
            // SAFETY: the carrier is valid for the duration of this call.
            let data = unsafe { c.data() };
            if data.len() >= 9 {
                state.last_id = u32::from_le_bytes([data[0], data[1], data[2], data[3]]); // id @0 LE
                state.last_b0 = data[8];                                                  // CAN data[0] @8
            }
            state.count += 1;

            if state.count == 16 && state.last_id == 0x100 && state.last_b0 == 15 {
                println!("RUST CAN TARGET PASS: rx=16 last_id=0x100 last_b0=15");
                let _ = std::io::stdout().flush();
            }

            FSS_SEND_OK
        });

        CanTargetRust { node }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanTargetRust);
