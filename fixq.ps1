#requires -Version 5.1
[CmdletBinding()]
param([string]$SourceRoot = '', [switch]$CheckOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'PC-RepairCommon.ps1')
$p = Resolve-RepairTarget -SourceRoot $SourceRoot -RelativePath 'crates\leonida-core\src\graphics.rs' -ScriptRoot $PSScriptRoot
$source = Read-RepairSource -Path $p
$t = $source.Text
$pairs = @(
  @('"window_mode = ""3"""', '"window_mode = \"3\""'),
  @('"window_mode = ""full"""', '"window_mode = \"full\""'),
  @('"resolution = ""1920"""', '"resolution = \"1920\""'),
  @('"resolution = ""1920x"""', '"resolution = \"1920x\""'),
  @('"resolution = ""big"""', '"resolution = \"big\""'),
  @('"window_mode = ""borderless"""', '"window_mode = \"borderless\""'),
  @('"resolution = ""desktop"""', '"resolution = \"desktop\""')
)
foreach ($pair in $pairs) {
  $n = ([regex]::Matches($t, [regex]::Escape($pair[0]))).Count
  if ($n -ne 1) { throw "match count $n for $($pair[0])" }
  $t = $t.Replace($pair[0], $pair[1])
}
Write-RepairSource -Path $p -Source $source -Text $t -CheckOnly:$CheckOnly
'ok'
