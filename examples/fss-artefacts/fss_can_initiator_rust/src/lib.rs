//! fss_can_initiator_rust — FSS artefact: faithful CAN initiator in Rust (cdylib).
//!
//! The Rust counterpart of fss_can_initiator_systemc.  On `Started` it emits N
//! CAN TX requests as **flat tlm::transaction** register-WRITEs on its outbound
//! endpoint "socket" — a CPU writing a CAN controller's transmit register
//! (address = CAN id, data = payload, length = dlc).  The controller derives the
//! can::frame.  A non-C++ initiator cannot build a live C++ generic payload, so
//! it authors the FLAT wire form directly (FSS_TLM_FLAT_*, the form a SystemC
//! initiator's live GP flattens to over a transport) — readable by any
//! controller, in any language, over any hop.
//!
//! The host binds "socket" to the controller's "tx" and fires Started.

use fss::{Artefact, Carrier, Endpoint, Node};
use std::ffi::c_void;

// Flat tlm::transaction constants (generated from transaction.jsonnet).
#[allow(dead_code, non_upper_case_globals)]
mod tlm {
    include!(concat!(env!("FSS_TLM_FLAT_RS")));
}
use tlm::*;

const FRAMES: u32 = 16;
const CAN_ID: u32 = 0x100;
const DLC: u32 = 8;
/// Flat-GP scratch buffer: large enough to cover every field offset the wire
/// serializer may read (the highest is tlm::GpOption@64).  Zeroed, so the
/// nullable fss:local-ptr fields (ByteEnable) carry a null pointer + zero length.
const GP_BYTES: usize = 72;

pub struct CanInitiatorRust {
    node: Node,
}

impl Artefact for CanInitiatorRust {
    fn create(_name: &str) -> Self {
        let mut node = Node::new();
        node.add_outbound("socket");
        let socket = node.endpoint_ptr("socket"); // stable; send installed at bind

        node.on_start(move || {
            for i in 0..FRAMES {
                // Payload: byte0 = frame index, bytes 1..8 = 1..7 (matches the
                // SystemC can_initiator model so every device's oracle agrees).
                let mut payload = [0u8; 8];
                payload[0] = (i & 0xFF) as u8;
                for (b, slot) in payload.iter_mut().enumerate().skip(1) {
                    *slot = b as u8;
                }

                let mut gp = [0u8; GP_BYTES];
                gp[FSS_TLM_OFF_txn_Locator..FSS_TLM_OFF_txn_Locator + 8]
                    .copy_from_slice(&(CAN_ID as u64).to_le_bytes());
                gp[FSS_TLM_OFF_txn_Operation..FSS_TLM_OFF_txn_Operation + 4]
                    .copy_from_slice(&1u32.to_le_bytes()); // txn::Operation = Write
                gp[FSS_TLM_OFF_txn_Length..FSS_TLM_OFF_txn_Length + 4]
                    .copy_from_slice(&DLC.to_le_bytes());
                gp[FSS_TLM_OFF_txn_StreamingWidth..FSS_TLM_OFF_txn_StreamingWidth + 4]
                    .copy_from_slice(&DLC.to_le_bytes());
                // txn::Data is an fss:local-ptr — store the payload's address @24.
                // Valid for the synchronous send: an in-proc peer derefs it before
                // send returns; a wire transport inlines `Length` bytes from it.
                let pp = payload.as_ptr() as u64;
                gp[FSS_TLM_OFF_txn_Data..FSS_TLM_OFF_txn_Data + 8]
                    .copy_from_slice(&pp.to_le_bytes());

                let mut c = Carrier {
                    id: FSS_TLM_FLAT_ID,
                    data_ptr: gp.as_mut_ptr() as *mut c_void,
                    data_size: GP_BYTES as u64,
                    meta_ptr: FSS_TLM_FLAT_META.as_ptr() as *mut c_void,
                    meta_size: FSS_TLM_FLAT_META.len() as u64,
                };
                // SAFETY: `socket` is a stable endpoint pointer from this node;
                // `c` (and the buffers it points at) live across the call.
                unsafe {
                    fss::send_on(socket, &mut c);
                }
            }
        });

        CanInitiatorRust { node }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanInitiatorRust);
