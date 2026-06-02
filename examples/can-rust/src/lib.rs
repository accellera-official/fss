//! can_target — a clean, FSS-independent CAN *target* model in Rust.
//!
//! No FSS.  A standalone CAN-shaped model: it accepts CAN frames and exposes
//! what it last received, mirroring the observable behaviour of the FMI
//! `can_target` (last_id / last_byte0 / rx_count).  The four corpus targets
//! (SystemC, FMI, Python, Rust) present the same CAN shape in their own
//! idiom, without sharing code — that is what lets an FSS federation wire
//! them together later.
//!
//! CAN frame shape (invented, deliberately CAN-like):
//!   id   : 11-bit / 29-bit identifier (stored as u32)
//!   data : up to 8 payload bytes (dlc = data.len())

/// A single CAN frame.
#[derive(Clone, Debug)]
pub struct CanFrame {
    pub id: u32,
    pub data: Vec<u8>,
}

impl CanFrame {
    pub fn new(id: u32, data: &[u8]) -> Self {
        CanFrame { id, data: data.to_vec() }
    }
    pub fn dlc(&self) -> usize {
        self.data.len()
    }
}

/// Receives CAN frames; exposes the last frame and a running count.
#[derive(Default, Debug)]
pub struct CanTarget {
    pub last_id: u32,
    pub last_byte0: u8,
    pub last_dlc: usize,
    pub rx_count: u64,
}

impl CanTarget {
    pub fn new() -> Self {
        CanTarget::default()
    }

    pub fn receive(&mut self, frame: &CanFrame) {
        self.last_id = frame.id;
        self.last_dlc = frame.dlc();
        self.last_byte0 = frame.data.first().copied().unwrap_or(0);
        self.rx_count += 1;
    }
}

/// Feed N frames (id 0x100, first byte = incrementing counter); return the
/// resulting target state.  Shared by the binary and the test.
pub fn run_selftest(n: u32) -> CanTarget {
    let mut tgt = CanTarget::new();
    for i in 0..n {
        let mut payload = vec![(i & 0xFF) as u8];
        payload.extend(1u8..8u8); // 8 bytes total, byte0 = i
        tgt.receive(&CanFrame::new(0x100, &payload));
    }
    tgt
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn receives_all_frames() {
        let n = 16;
        let tgt = run_selftest(n);
        assert_eq!(tgt.rx_count, n as u64);
        assert_eq!(tgt.last_id, 0x100);
        assert_eq!(tgt.last_byte0, ((n - 1) & 0xFF) as u8);
    }
}
