#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$SourceRoot = '',
    [string]$PatchPath = '',
    [switch]$Json
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = $PSScriptRoot
$findings = New-Object 'System.Collections.Generic.List[object]'
function Add-Finding([string]$Name, [string]$State, [string]$Detail) {
    $findings.Add([pscustomobject]@{ name=$Name; state=$State; detail=$Detail })
}
function Has-File([string]$Root, [string]$Path) {
    return (Test-Path -LiteralPath (Join-Path $Root $Path) -PathType Leaf)
}
function Read-Cim([string]$Class) {
    try { Get-CimInstance -ClassName $Class -ErrorAction Stop }
    catch { Add-Finding $Class 'unknown' 'Windows hardware query unavailable.' }
}
function Find-Tool([string]$Name) {
    $command = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -eq $command) { return $null }
    return $command.Source
}
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    throw 'This diagnostic is intended for Windows.'
}
$os = Read-Cim 'Win32_OperatingSystem' | Select-Object -First 1
$cpus = @(Read-Cim 'Win32_Processor')
$gpus = @(Read-Cim 'Win32_VideoController')
if ($null -ne $os) {
    Add-Finding 'Windows' 'info' ("{0}; build {1}; {2}" -f $os.Caption,$os.BuildNumber,$os.OSArchitecture)
    $ram = [math]::Round([double]$os.TotalVisibleMemorySize / 1MB, 1)
    Add-Finding 'Usable RAM' 'info' ("{0} GiB (not a game requirement)" -f $ram)
}
if (-not [Environment]::Is64BitOperatingSystem) {
    Add-Finding '64-bit Windows' 'blocked' 'A 64-bit OS is required for the native x64 workflow.'
} else {
    Add-Finding '64-bit Windows' 'info' 'Detected; check actual CPU target separately.'
}
foreach ($cpu in $cpus) {
    Add-Finding 'CPU' 'info' ("{0}; {1} logical processors; architecture code {2}" -f $cpu.Name,$cpu.NumberOfLogicalProcessors,$cpu.Architecture)
    if ($cpu.Architecture -eq 12) {
        Add-Finding 'ARM64 host' 'warning' 'Native x64 compatibility is unverified on Windows ARM.'
    }
}
foreach ($gpu in $gpus) {
    Add-Finding 'GPU' 'info' ("{0}; driver {1}; status {2}" -f $gpu.Name,$gpu.DriverVersion,$gpu.Status)
}
if ($gpus.Count -eq 0) { Add-Finding 'GPU' 'unknown' 'No adapter information returned.' }
$nativeSystem = if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
    Join-Path $env:windir 'Sysnative'
} else { Join-Path $env:windir 'System32' }
foreach ($dll in @('d3d12.dll','dxgi.dll','vulkan-1.dll')) {
    $present = Test-Path -LiteralPath (Join-Path $nativeSystem $dll) -PathType Leaf
    if ($present) { Add-Finding $dll 'info' 'Loader present; GPU feature support is not established.' }
    else { Add-Finding $dll 'warning' 'Loader not found in the native Windows system directory.' }
}
foreach ($tool in @('git.exe','rustc.exe','cargo.exe','node.exe','npm.cmd')) {
    if ($null -eq (Find-Tool $tool)) { Add-Finding $tool 'warning' 'Not found on PATH.' }
    else { Add-Finding $tool 'info' 'Found on PATH; version and toolchain target not verified.' }
}
if ([string]::IsNullOrWhiteSpace($SourceRoot)) {
    $SourceRoot = Join-Path $repo 'upstream/VIctory-NVIDIA'
}
$victoryReady = (Has-File $SourceRoot 'Cargo.toml') -and
    (Has-File $SourceRoot 'crates/victory-gpu/Cargo.toml') -and
    (Has-File $SourceRoot 'crates/victory-hle/Cargo.toml')
$legacyReady = (Has-File $SourceRoot 'Cargo.toml') -and
    (Has-File $SourceRoot 'crates/leonida-gpu/Cargo.toml') -and
    (Has-File $SourceRoot 'crates/leonida-hle/Cargo.toml')
$nativeReady = $victoryReady -or $legacyReady
if ($victoryReady) { Add-Finding 'VIctory-NVIDIA' 'info' 'Expected upstream manifests found; build not verified.' }
elseif ($legacyReady) { Add-Finding 'VIctory-NVIDIA' 'warning' 'Legacy Leonida checkout, not the pinned VIctory-NVIDIA base.' }
else { Add-Finding 'VIctory-NVIDIA' 'blocked' 'Initialize the upstream submodule or supply its source directory.' }
$browserReady = (Has-File $repo 'src/main.ts') -and (Has-File $repo 'src/ui/styles.css')
if ($nativeReady) { Add-Finding 'Native Rust sources' 'info' 'Expected manifests found; compilation not verified.' }
else { Add-Finding 'Native Rust sources' 'blocked' 'Missing Cargo workspace or crate manifests. Supply the original source checkout with -SourceRoot.' }
if ($browserReady) { Add-Finding 'Browser sources' 'info' 'Entry point and CSS found; compilation not verified.' }
else { Add-Finding 'Browser sources' 'blocked' 'Missing src/main.ts or src/ui/styles.css.' }

$patchState = 'not requested'
if (-not [string]::IsNullOrWhiteSpace($PatchPath)) {
    $git = Find-Tool 'git.exe'
    if (-not $nativeReady -or $null -eq $git) {
        $patchState = 'blocked'
        Add-Finding 'Patch dry run' 'blocked' 'Native source checkout and Git are required.'
    } elseif (-not (Test-Path -LiteralPath $PatchPath -PathType Leaf)) {
        $patchState = 'blocked'
        Add-Finding 'Patch dry run' 'blocked' 'Patch file does not exist.'
    } else {
        $root = (Resolve-Path -LiteralPath $SourceRoot).ProviderPath
        $patch = (Resolve-Path -LiteralPath $PatchPath).ProviderPath
        # Do not apply, stage, compile or execute anything.
        # Run with Continue so native stderr can be captured on Windows PowerShell 5.1.
        $oldPreference = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            $output = @(& $git -C $root apply --check -- $patch 2>&1)
            $code = $LASTEXITCODE
        } finally { $ErrorActionPreference = $oldPreference }
        if ($code -eq 0) {
            $patchState = 'passed'
            Add-Finding 'Patch dry run' 'info' 'Git reports that the patch applies cleanly. No files changed.'
        } else {
            $patchState = 'failed'
            Add-Finding 'Patch dry run' 'blocked' ("Git exit {0}: {1}" -f $code, (($output | ForEach-Object { $_.ToString() }) -join [Environment]::NewLine))
        }
    }
}
$report = [pscustomobject]@{
    nativeSourcePresent = $nativeReady
    victorySourcePresent = $victoryReady
    legacySourcePresent = $legacyReady
    browserSourcePresent = $browserReady
    patchCheck = $patchState
    findings = $findings.ToArray()
}
if ($Json) { $report | ConvertTo-Json -Depth 5 }
else { $report.findings | Format-Table name,state,detail -Wrap -AutoSize }
# A diagnostic is not a successful build or a GPU capability test.
