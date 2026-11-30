#requires -Version 5.1
[CmdletBinding()]
param([string]$SourceRoot = '', [switch]$CheckOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'PC-RepairCommon.ps1')
$p = Resolve-RepairTarget -SourceRoot $SourceRoot -RelativePath 'crates\leonida-core\src\switches.rs' -ScriptRoot $PSScriptRoot
$source = Read-RepairSource -Path $p
$t = $source.Text
function Sub([string]$old, [string]$new) {
  $n = ([regex]::Matches($t, [regex]::Escape($old))).Count
  if ($n -ne 1) { throw "match count $n" }
  $script:t = $t.Replace($old, $new)
}

$anchorFrame = @(
'    Switch {',
'        name: "LEONIDA_FRAME_INTERVAL_US",'
) -join "`n"
$newFrame = @(
'    Switch {',
'        name: "LEONIDA_WINDOW_MODE",',
'        label: "WINDOW",',
'        help: "How the game fills the screen: a framed window, the whole screen without a frame, \',
'               or the screen switched to it. Alt+Enter flips it.",',
'        group: Group::Display,',
'        values: &[c("0", "WINDOWED"), c("1", "BORDERLESS"), c("2", "FULLSCREEN")],',
'        default: "0",',
'        live: true,',
'    },',
'    Switch {',
'        name: "LEONIDA_FRAME_INTERVAL_US",'
) -join "`n"
Sub $anchorFrame $newFrame

$oldFull = @(
'        name: "LEONIDA_FULLSCREEN",',
'        label: "FULLSCREEN",',
'        help: "The game''s window covers the whole screen, without a border.",',
'        group: Group::Display,',
'        values: OFF_ON,',
'        default: "0",',
'        live: false,',
'    },'
) -join "`n"
$newFull = @(
'        name: "LEONIDA_FULLSCREEN",',
'        label: "FULLSCREEN (OLD)",',
'        help: "The older on/off form of WINDOW: =1 starts in the whole screen without a frame. \',
'               WINDOW is the menu''s.",',
'        group: Group::Display,',
'        values: OFF_ON,',
'        default: "0",',
'        live: false,',
'    },',
'    Switch {',
'        name: "LEONIDA_RESOLUTION",',
'        label: "RESOLUTION",',
'        help: "The size the picture fills the screen at: native, the desktop''s, or WIDTHxHEIGHT. \',
'               The game still draws at the console''s size.",',
'        group: Group::Display,',
'        values: &[c("native", "NATIVE"), c("desktop", "DESKTOP"), c("1920x1080", "1920x1080"),',
'                  c("2560x1440", "2560x1440"), c("3840x2160", "3840x2160")],',
'        default: "native",',
'        live: false,',
'    },'
) -join "`n"
Sub $oldFull $newFull

$oldList = @(
'                "LEONIDA_PANEL",',
'                "LEONIDA_FRAME_INTERVAL_US",'
) -join "`n"
$newList = @(
'                "LEONIDA_PANEL",',
'                "LEONIDA_WINDOW_MODE",',
'                "LEONIDA_FRAME_INTERVAL_US",'
) -join "`n"
Sub $oldList $newList

Write-RepairSource -Path $p -Source $source -Text $t -CheckOnly:$CheckOnly
'ok'
