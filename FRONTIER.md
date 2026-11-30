# Frontier — build and qualification

Frontier is a build-and-validation layer for the pinned VIctory-NVIDIA source, not an independent renderer fork. It makes no title compatibility or FPS claims. All test steps use source or synthetic fixtures only.

## Requirements

- Native x64 Windows 10/11, Git, Rustup, and Visual Studio Build Tools with Desktop development with C++ and a Windows SDK.
- Upstream recommends 32 GB RAM, SSD, and a recent NVIDIA RTX driver for its runtime. This is not a guarantee. The GTX 1660 Super and non-NVIDIA GPUs are not qualified.

## Reproducible build

From a Git checkout of this branch, in x64 PowerShell:

    .\Frontier-Build.ps1 -Initialize -Validate

Initialize fetches the pinned upstream Git submodule only if missing and installs the exact Rust toolchain from its manifest. Validate runs both upstream Clippy gates and the workspace test suite. All Cargo operations are locked to the upstream Cargo.lock. The script refuses modified or mismatched upstream checkouts.

An optional synthetic device test, on a real Windows GPU, is:

    .\Frontier-Build.ps1 -GpuSmoke

This invokes the existing upstream list_memory smoke example (bounded upload workload), not a title executable. A pass does not establish complete game or shader compatibility. If you want the entire suite and GPU smoke in one receipt, pass both -Validate and -GpuSmoke.

## Output

- frontier-build/x86_64-pc-windows-msvc/release/victory.exe (local build; no title data)
- frontier-build/build-receipt.json (upstream pin, toolchain, SHA-256 and completed checks)

CI runs on Windows and publishes a receipt if all build/test gates pass. GitHub-hosted runners are not real gaming GPU qualification machines. Do not report a passed build until a successful workflow and receipt exist.

## Release acceptance

1. CI: both Clippy gates, workspace tests, release compilation and CLI startup.
2. Hardware: synthetic GPU smoke on each actual PC, then vendor-specific driver and shader model verification.
3. Runtime: separately measure application stability, frame time and VRAM on authorized software only. No title artifacts or derived game data are committed.

The parent repository retains the historical patches for review; they are not used by the Frontier build. Upstream GPL-3.0-or-later licensing applies to the native code and built executable.
