//! fss_can_controller_rust — FSS artefact: faithful CAN controller in Rust.
//!
//! The Rust counterpart of fss_can_controller_systemc.  It receives a round-trip
//! TX register-WRITE on "tx" and DERIVES a can::frame, broadcast one-way on
//! "can_tx".  Two carriers meet here: a TLM txn in, a can::frame out — a real
//! translate, not a relay.
//!
//! A Rust controller cannot take a C++ producer's native fast path (a static_cast
//! of a live tlm_generic_payload), because the core::TypeId value carried in-proc
//! won't match its own runtime.  But it does NOT need to: it ACCEPTS both the live
//! carrier (FSS_TLM_LIVE_ID, in-proc — data_ptr is the live C++ object) and the
//! flat one (FSS_TLM_FLAT_ID, off a wire) and reads fields at the meta-described
//! offsets, which are identical for both (the flat form only drops core::TypeId).
//! This is the core point of the standard — every language interoperates in-proc
//! through the meta, not through a shared C++ ABI.
//!
//!   "tx"     inbound  — tlm::transaction register-write (live or flat; round-trip).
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

        // A local notion of simulated time: every simulator (FMI, SystemC, Rust,
        // Python) advances time as it processes.  For Rust there is no kernel, so
        // it is invented — a per-frame tick.  (Real cross-node time sync is a
        // separate, future concern; this just establishes that the controller
        // HAS a clock it advances when it derives a frame.)
        const TICK: f64 = 0.001; // seconds advanced per derived frame
        let mut sim_time: f64 = 0.0;

        node.add_endpoint("tx", move |c: &mut Carrier| {
            // Accept BOTH the live and flat tlm::transaction carriers.  In-proc
            // an upstream SystemC initiator hands over a LIVE generic payload
            // (FSS_TLM_LIVE_ID, data_ptr IS the C++ object); a wire transport
            // delivers the FLAT form.  A non-C++ controller cannot take the
            // producer's native fast path (the core::TypeId value won't match
            // its runtime) — so it DECLINES the cast and reads fields at the
            // meta-described offsets, which are IDENTICAL for live and flat (the
            // flat form only drops core::TypeId).  This is the whole point of the
            // standard: every language interoperates in-proc via the meta, not a
            // shared C++ ABI.  See typeid-crosslang-decision.
            if c.id != tlm::FSS_TLM_FLAT_ID && c.id != tlm::FSS_TLM_LIVE_ID {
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
            // Time advances as the controller processes this transmit request.
            sim_time += TICK;
            debug_assert!(sim_time > 0.0); // the controller's local clock has advanced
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
