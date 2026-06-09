//! fss_can_controller_rust — FSS artefact: faithful CAN controller in Rust.
//!
//! The Rust counterpart of fss_can_controller_systemc.  It receives a round-trip
//! TX register-WRITE on "tx" and DERIVES a can::frame, broadcast one-way on
//! "can_tx".  Two carriers meet here: a TLM txn in, a can::frame out — a real
//! translate, not a relay.
//!
//! A Rust controller cannot deref a live C++ generic payload, so it consumes the
//! FLAT tlm::transaction form (FSS_TLM_FLAT_ID) — what a wire transport produces
//! from a SystemC initiator's live GP, and what a Rust initiator emits directly.
//! The flat layout's field offsets equal the live form's (the wire transport
//! only drops core::TypeId), so a fixed-offset read works for both.  A live GP
//! arriving in-proc (id = the live FSS_TLM_ID) is rejected — that combination is
//! infeasible across a Rust node (gated out in the matrix).
//!
//!   "tx"     inbound  — flat tlm::transaction register-write (round-trip ack).
//!   "can_tx" outbound — can::frame (one-way); bound downstream by the host.

use fss::{Artefact, Carrier, Endpoint, Node, FSS_SEND_NO_RECEIVER};
use std::ffi::c_void;

#[allow(dead_code, non_upper_case_globals)]
mod tlm {
    include!(concat!(env!("FSS_TLM_FLAT_RS")));
}
#[allow(dead_code, non_upper_case_globals)]
mod can {
    include!(concat!(env!("FSS_CAN_FLAT_RS")));
}

pub struct CanControllerRust {
    node: Node,
}

impl Artefact for CanControllerRust {
    fn create(_name: &str) -> Self {
        let mut node = Node::new();
        node.add_outbound("can_tx");
        let can_tx = node.endpoint_ptr("can_tx"); // stable; send installed at bind

        node.add_endpoint("tx", move |c: &mut Carrier| {
            // Only the flat TLM carrier is consumable by a non-C++ controller.
            if c.id != tlm::FSS_TLM_FLAT_ID {
                return FSS_SEND_NO_RECEIVER;
            }
            // SAFETY: the carrier is valid for the duration of this call.
            let data = unsafe { c.data_mut() };
            if data.len() < tlm::FSS_TLM_OFF_txn_Status + 4 {
                return FSS_SEND_NO_RECEIVER;
            }

            // Derive the CAN fields from the register-write.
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
            // txn::Data is an fss:local-ptr: read the payload's address @24.  In
            // proc it is the initiator's buffer; over a wire the transport has
            // re-pointed it into a scratch buffer valid for this call.
            let pptr = u64::from_le_bytes(
                data[tlm::FSS_TLM_OFF_txn_Data..tlm::FSS_TLM_OFF_txn_Data + 8]
                    .try_into()
                    .unwrap(),
            ) as *const u8;

            // Build the can::frame {id u32@0, ide@4, op@5, dlc u16@6, data@8}.
            let n = dlc.min(8) as usize;
            let mut frame = [0u8; 16];
            frame[can::FSS_CAN_OFF_txn_Locator..can::FSS_CAN_OFF_txn_Locator + 4]
                .copy_from_slice(&id.to_le_bytes());
            frame[can::FSS_CAN_OFF_can_Ide] = 0; // Standard
            frame[can::FSS_CAN_OFF_txn_Operation] = 0; // Write
            frame[can::FSS_CAN_OFF_txn_Length..can::FSS_CAN_OFF_txn_Length + 2]
                .copy_from_slice(&(dlc as u16).to_le_bytes());
            if !pptr.is_null() && n > 0 {
                // SAFETY: pptr points at `dlc` payload bytes valid for this call.
                let payload = unsafe { std::slice::from_raw_parts(pptr, n) };
                frame[can::FSS_CAN_OFF_txn_Data..can::FSS_CAN_OFF_txn_Data + n]
                    .copy_from_slice(payload);
            }

            let mut fc = Carrier {
                id: can::FSS_CAN_FLAT_ID,
                data_ptr: frame.as_mut_ptr() as *mut c_void,
                data_size: frame.len() as u64,
                meta_ptr: can::FSS_CAN_FLAT_META.as_ptr() as *mut c_void,
                meta_size: can::FSS_CAN_FLAT_META.len() as u64,
            };
            // SAFETY: `can_tx` is a stable endpoint pointer from this node.
            let rc = unsafe { fss::send_on(can_tx, &mut fc) };

            // Ack the round-trip: write txn::Status = Ok (1).
            data[tlm::FSS_TLM_OFF_txn_Status..tlm::FSS_TLM_OFF_txn_Status + 4]
                .copy_from_slice(&1i32.to_le_bytes());
            rc
        });

        CanControllerRust { node }
    }

    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
        self.node.endpoint_ptr(name)
    }
}

fss::fss_export_artefact!(CanControllerRust);
