# Windows PC compatibility tools

Two different projects are represented in this upload: the browser sandbox metadata (package.json) and native Rust patch files. The native baseline is now the pinned upstream submodule. The browser source and the legacy Leonida source remain absent. These tools do not supply either missing project, run a game, or establish FPS.

## Diagnostics (Windows PowerShell 5.1 or PowerShell 7)

    .\Check-PCCompatibility.ps1
    .\Check-PCCompatibility.ps1 -Json
    .\Check-PCCompatibility.ps1 -SourceRoot 'D:\Projects\leonida'
    .\Check-PCCompatibility.ps1 -SourceRoot 'D:\Projects\leonida' -PatchPath '.\wip-window.patch'

The report lists the OS, CPU, RAM, GPU names/drivers, loader presence, PATH tools and required source files. DLL presence is not proof of GPU feature support. It does not download/install anything, elevate privileges, alter drivers or launch a game. The optional patch check uses git apply --check and does not apply changes. Patch paths are relative to the caller's current directory. The report is informational; inspect the findings rather than treating process exit code as a compatibility certification.

## Repair scripts

The nine existing fix*.ps1 scripts accept -SourceRoot and -CheckOnly. The legacy repair scripts still select the nested leonida workspace if it exists, otherwise the script directory. They intentionally do not target VIctory-NVIDIA: their anchors and crate names differ. Their original text replacement logic and expected anchors remain unchanged.

    .\fixmenu.ps1 -SourceRoot 'D:\Projects\leonida' -CheckOnly

CheckOnly validates the individual script's anchors without writing. It is not a whole patch sequence test. Without CheckOnly a script writes only after all of its anchor checks succeed; it preserves uniform LF/CRLF and UTF-8 BOM, rejects mixed line endings and invalid UTF-8, and attempts an atomic file replacement with a uniquely named backup beside the target. Use a clean Git checkout on NTFS, review the diff, and keep the backup until verified. Other filesystems may reject File.Replace; no non-atomic fallback is attempted. Run only the repair that matches your exact source revision; do not blindly run every script.

## Required validation after restoring source

- Build on x64 Windows with the pinned VIctory-NVIDIA Rust toolchain and dependencies. Test Windows 10 and 11 separately.
- Test actual device creation and rendering on NVIDIA, AMD and Intel adapters; do not infer support from driver names or DLL presence.
- Test resize, Alt+Enter, borderless/fullscreen, DPI scaling, multiple monitors, device loss and recovery.
- Measure frame times, VRAM usage and shader-cache cold/warm behavior on the same scene before and after changes.
- Validate the browser project independently once src/ and tests/ have been restored.

Status: tooling changes only. No Windows execution, Rust build, GPU validation or FPS measurement has been performed for this branch.
