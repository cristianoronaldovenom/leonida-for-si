#requires -Version 5.1
[CmdletBinding()]
param([string]$SourceRoot = '', [switch]$CheckOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'PC-RepairCommon.ps1')
$p = Resolve-RepairTarget -SourceRoot $SourceRoot -RelativePath 'crates\leonida-gpu\src\menu.rs' -ScriptRoot $PSScriptRoot
$source = Read-RepairSource -Path $p
$t = $source.Text
$old = @('                "LEONIDA_PANEL",','                "LEONIDA_FRAME_INTERVAL_US"') -join "`n"
$new = @('                "LEONIDA_PANEL",','                "LEONIDA_WINDOW_MODE",','                "LEONIDA_FRAME_INTERVAL_US"') -join "`n"
$n = ([regex]::Matches($t, [regex]::Escape($old))).Count
if ($n -ne 1) { throw "match $n" }
$t = $t.Replace($old, $new)
Write-RepairSource -Path $p -Source $source -Text $t -CheckOnly:$CheckOnly
'ok'
