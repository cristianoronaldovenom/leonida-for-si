#requires -Version 5.1
[CmdletBinding()]
param([string]$SourceRoot = '', [switch]$CheckOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'PC-RepairCommon.ps1')
$p = Resolve-RepairTarget -SourceRoot $SourceRoot -RelativePath 'crates\leonida-hle\src\modules\lifecycle.rs' -ScriptRoot $PSScriptRoot
$source = Read-RepairSource -Path $p
$t = $source.Text

function Sub([string]$old, [string]$new) {
  $n = ([regex]::Matches($t, [regex]::Escape($old))).Count
  if ($n -ne 1) { throw "match count $n for: $($old.Substring(0, [Math]::Min(60, $old.Length)))" }
  $script:t = $t.Replace($old, $new)
}

# A. fullscreen_box + spawn_backdrop + fullscreen  ->  covering
$startA = '/// Computes the centred `(x, y, w, h)` box'
$endA   = "`n/// The style bits of a borderless full-screen window"
$i = $t.IndexOf($startA); $j = $t.IndexOf($endA)
if ($i -lt 0 -or $j -lt 0 -or $j -le $i) { throw 'A bounds' }
$newA = @(
'/// A window that will cover the screen loses its frame before it is first',
'/// shown, at the size [`fit`] gave it: the presenter lays the mode out again',
'/// with the picture''s size and switches the display for fullscreen.',
'fn covering(hwnd: HWND, orig_w: i32, orig_h: i32) {',
'    let mode = leonida_gpu::window::spec().mode;',
'    if !mode.covers() {',
'        return;',
'    }',
'    ensure_dpi_aware();',
'    // SAFETY: this thread owns the window it just created.',
'    let (width, height) = unsafe {',
'        if orig_w > 0 && orig_h > 0 {',
'            (orig_w, orig_h)',
'        } else {',
'            let mut client = RECT::default();',
'            if wm::GetClientRect(hwnd, &raw mut client) == 0 {',
'                (wm::GetSystemMetrics(wm::SM_CXSCREEN), wm::GetSystemMetrics(wm::SM_CYSCREEN))',
'            } else {',
'                (client.right.max(1), client.bottom.max(1))',
'            }',
'        }',
'    };',
'    leonida_gpu::window::place_raw(hwnd, (width as u32, height as u32), mode);',
'}',
''
) -join "`n"
$t = $t.Substring(0, $i) + $newA + $t.Substring($j)

# B. borderless_style .. toggle_fullscreen (keeps is_alt_enter)
$startB = '/// The style bits of a borderless full-screen window'
$endB   = "`n/// Alt+Enter as the window procedure sees it"
$i = $t.IndexOf($startB); $j = $t.IndexOf($endB)
if ($i -lt 0 -or $j -lt 0 -or $j -le $i) { throw 'B bounds' }
$t = $t.Substring(0, $i) + $t.Substring($j + 1)

# C. helpers become test-only; drop window_limit
Sub "fn parse_window_limit(value: &str)" "fn parse_window_limit(value: &str)"
Sub "`nfn parse_window_limit(value: &str)" "`n#[cfg(test)]`nfn parse_window_limit(value: &str)"
$oldLimit = @(
'',
'fn window_limit() -> Option<(i32, i32)> {',
'    static LIMIT: std::sync::OnceLock<Option<(i32, i32)>> = std::sync::OnceLock::new();',
'    *LIMIT.get_or_init(|| {',
'        let value = std::env::var_os("LEONIDA_WINDOW_MAX")?;',
'        let parsed = value.to_str().and_then(parse_window_limit);',
'        if parsed.is_none() {',
'            tracing::warn!(',
'                ?value,',
'                "ignoring invalid LEONIDA_WINDOW_MAX; expected positive WIDTHxHEIGHT"',
'            );',
'        }',
'        parsed',
'    })',
'}',
''
) -join "`n"
Sub $oldLimit ''
Sub "`nfn fit_with_limit(" "`n#[cfg(test)]`nfn fit_with_limit("
Sub "`n/// ``width`` x ``height`` scaled down to fit ``area``, or unchanged if it fits`n/// (or is ``CW_USEDEFAULT``).`nfn fit_into(" "`n/// ``width`` x ``height`` scaled down to fit ``area``, or unchanged if it fits`n/// (or is ``CW_USEDEFAULT``).`n#[cfg(test)]`nfn fit_into("

Write-RepairSource -Path $p -Source $source -Text $t -CheckOnly:$CheckOnly
'ok A-C'
