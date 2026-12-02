// SPDX-License-Identifier: GPL-3.0-or-later
fn main() -> anyhow::Result<()> {
    let args: Vec<_> = std::env::args().skip(1).collect();
    let warp = match args.as_slice() {
        [] => false,
        [s] if s == "--warp" => true,
        _ => anyhow::bail!("usage: frontier_queue_smoke [--warp]"),
    };
    let words = victory_gpu::frontier_queue_smoke(warp)?;
    println!("PASS: {} queue qualification, COPY -> COMPUTE -> DIRECT, {words} checked words",
        if warp { "WARP" } else { "default adapter" });
    Ok(())
}
