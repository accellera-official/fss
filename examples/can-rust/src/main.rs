//! Standalone self-test runner for the Rust CAN target (no FSS).
//! Mirrors the other corpus targets' console output.

use can_target::run_selftest;

fn main() -> std::process::ExitCode {
    const N: u32 = 16;
    let tgt = run_selftest(N);

    println!(
        "received={} last_id=0x{:X} last_byte0={}",
        tgt.rx_count, tgt.last_id, tgt.last_byte0
    );

    if tgt.rx_count == N as u64
        && tgt.last_id == 0x100
        && tgt.last_byte0 == ((N - 1) & 0xFF) as u8
    {
        println!("[OK] rust can_target: {N} CAN frames received");
        std::process::ExitCode::SUCCESS
    } else {
        println!("[FAIL] rust can_target mismatch");
        std::process::ExitCode::FAILURE
    }
}
