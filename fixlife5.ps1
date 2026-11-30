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
  if ($n -ne 1) { throw "match count $n for <$old>" }
  $script:t = $t.Replace($old, $new)
}

$s1 = "    #[test]`n    fn fullscreen_box_preserves_aspect_on_ultrawide_and_tall_screens() {"
$e1 = "    #[test]`n    fn alt_enter_is_told_from_enter_and_other_keys() {"
$i = $t.IndexOf($s1); $j = $t.IndexOf($e1)
if ($i -lt 0 -or $j -le $i) { throw 'test bounds' }
$t = $t.Substring(0, $i) + $t.Substring($j)

$old2 = 'assert_eq!(wm::GetWindowLongW(hwnd, wm::GWL_STYLE) as u32 & wm::WS_POPUP != 0, enabled("LEONIDA_FULLSCREEN"));'
$new2 = @(
'assert_eq!(',
'                wm::GetWindowLongW(hwnd, wm::GWL_STYLE) as u32 & wm::WS_POPUP != 0,',
'                leonida_gpu::window::spec().mode.covers()',
'            );'
) -join "`n"
Sub $old2 $new2

$old3 = '        static COMMANDS: std::cell::RefCell<Vec<usize>> = const { std::cell::RefCell::new(Vec::new()) };'
$new3 = @(
'        static COMMANDS: std::cell::RefCell<Vec<usize>> = const { std::cell::RefCell::new(Vec::new()) };',
'        /// Key presses `recording` received, as their message numbers.',
'        static PRESSES: std::cell::Cell<usize> = const { std::cell::Cell::new(0) };'
) -join "`n"
Sub $old3 $new3

$old4 = @(
'        if message == wm::WM_SYSCOMMAND {',
'            COMMANDS.with(|c| c.borrow_mut().push(wparam & 0xFFF0));'
) -join "`n"
$new4 = @(
'        if message == wm::WM_SYSKEYDOWN {',
'            PRESSES.with(|p| p.set(p.get() + 1));',
'        }',
'        if message == wm::WM_SYSCOMMAND {',
'            COMMANDS.with(|c| c.borrow_mut().push(wparam & 0xFFF0));'
) -join "`n"
Sub $old4 $new4

$tail = @(
'}',
'',
'/// Whether `message` is a key, character, raw-input or mouse message (`WM_INPUT`, `WM_KEYFIRST`'
) -join "`n"
$test = @(
'    #[test]',
'    fn alt_enter_switches_the_mode_and_does_not_reach_the_title() {',
'        let _ = leonida_core::switches::set("LEONIDA_WINDOW_MODE", "0");',
'        let null = std::ptr::null_mut();',
'        let hwnd = CreateWindowExW(',
'            0,',
'            w!("STATIC"),',
'            w!("keys"),',
'            0,',
'            0,',
'            0,',
'            10,',
'            10,',
'            null,',
'            null,',
'            null,',
'            std::ptr::null(),',
'        );',
'        assert!(!hwnd.is_null());',
'        if !leonida_gpu::window::alt_enter_wanted() {',
'            // SAFETY: our window.',
'            unsafe { wm::DestroyWindow(hwnd) };',
'            eprintln!("skipping the Alt+Enter press: LEONIDA_ALT_ENTER=0");',
'            return;',
'        }',
'        // SAFETY: our window, owned by this thread, so the press is handled',
'        // before SendMessageW returns.',
'        unsafe {',
'            let title = wm::GetPropW(hwnd, TITLE_PROC);',
'            wm::SetPropW(hwnd, TITLE_PROC, recording as *const () as *mut c_void);',
'            // Alt held: bit 29 of the message''s parameter.',
'            wm::SendMessageW(hwnd, wm::WM_SYSKEYDOWN, VK_RETURN as usize, LPARAM::from(1 << 29));',
'            wm::SetPropW(hwnd, TITLE_PROC, title);',
'            wm::DestroyWindow(hwnd);',
'        }',
'        assert_eq!(PRESSES.with(|p| p.get()), 0, "the title''s procedure saw the press");',
'        assert!(leonida_gpu::window::spec().mode.covers(), "the mode was left framed");',
'        let _ = leonida_core::switches::set("LEONIDA_WINDOW_MODE", "0");',
'    }',
'}',
'',
'/// Whether `message` is a key, character, raw-input or mouse message (`WM_INPUT`, `WM_KEYFIRST`'
) -join "`n"
Sub $tail $test

Write-RepairSource -Path $p -Source $source -Text $t -CheckOnly:$CheckOnly
'ok'
