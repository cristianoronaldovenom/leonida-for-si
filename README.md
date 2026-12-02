# Leonida-for-si — VIctory-NVIDIA baseline

This branch pins the source-only upstream [trustno1-coder/VIctory-NVIDIA](https://github.com/trustno1-coder/VIctory-NVIDIA) as a Git submodule at `upstream/VIctory-NVIDIA`.

Upstream commit: `e1251c3199465565147711887351d80359162bb0`.

The upstream Rust workspace uses `victory-*` crates and its own GPL-3.0-or-later licensing. The existing root MIT license is not a replacement for the upstream license. See the upstream LICENSE and notices. No game assets or binaries are added here.

## Project layout

- `upstream/VIctory-NVIDIA/`: pinned native upstream source reference.
- `Check-PCCompatibility.ps1`: read-only Windows hardware and source checks.
- `PC-COMPATIBILITY.md`: diagnostics and limitations.
- Root `fix*.ps1` and `*.patch`: historical Leonida edits; not ported or automatically applied.
- `BROWSER-README.md`: original browser-project README, preserved for reference.

The parent repository is an integration and diagnostics wrapper, not a merged or independently buildable native fork. The upstream source is available through Git submodule initialization; ZIP archives of the parent do not include submodule contents. Engine modifications and GPU performance remain unverified.

## Frontier build

See [FRONTIER.md](FRONTIER.md) for a reproducible native Windows release build, workspace validation and optional synthetic GPU smoke test. See the Actions tab for actual build status.
