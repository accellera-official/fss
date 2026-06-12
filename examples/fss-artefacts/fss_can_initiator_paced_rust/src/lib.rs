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
    node: Node,
    _ts: TimeSync,
}

impl Artefact for CanInitiatorPacedRust {
    fn create(name: &str) -> Self {
        let nm = if name.is_empty() { "rust-init" } else { name };
        let mut node = Node::new();
        node.add_outbound("socket");
        let socket = SendPtr(node.endpoint_ptr("socket"));

        let ts = TimeSync::new(nm)
            .stop_on_peer_detach() // controller detach → we stop → cascade
            .on_tick({
                // `sent` is owned by this FnMut (the clock thread is its sole
                // caller); the socket ptr is captured as usize so the closure is Send.
                let socket = socket.0 as usize;
                let mut sent: u32 = 0;
                move |_now_ps: u64| {
                    if sent >= FRAMES {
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

        CanInitiatorPacedRust { node, _ts: ts }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanInitiatorPacedRust);
