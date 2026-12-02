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
  if ($n -ne 1) { throw "match count $n" }
  $script:t = $t.Replace($old, $new)
}

# E. the creation hook calls covering
Sub '            fullscreen(hwnd, orig_w, orig_h);' '            covering(hwnd, orig_w, orig_h);'

# F. Alt+Enter is taken with the mode switch before anything else
$anchor = @(
'    // A close asked of the window ends the title as the console would (`close_request`).'
) -join "`n"
$newBlock = @(
'    // Alt+Enter switches between the framed window and the last covering',
'    // mode; the presenter lays it out at the next frame. Taken here so the',
'    // title''s own toggle does not run as well.',
'    if message == wm::WM_SYSKEYDOWN',
'        && wparam == VK_RETURN as usize',
'        && lparam & (1 << 29) != 0',
'        && hwnd as usize == TOP_WINDOW.load(Ordering::Relaxed)',
'        && leonida_gpu::window::alt_enter_wanted()',
'    {',
'        leonida_gpu::window::alt_enter_raw(hwnd);',
'        return 0;',
'    }',
'    // A close asked of the window ends the title as the console would (`close_request`).'
) -join "`n"
Sub $anchor $newBlock

# imports gain VK_RETURN, drop VK_MENU into the same line
Sub 'use windows_sys::Win32::UI::Input::KeyboardAndMouse::{GetAsyncKeyState, VK_MENU};' 'use windows_sys::Win32::UI::Input::KeyboardAndMouse::{GetAsyncKeyState, VK_MENU, VK_RETURN};'

Write-RepairSource -Path $p -Source $source -Text $t -CheckOnly:$CheckOnly
'ok'
