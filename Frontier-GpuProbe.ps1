#requires -Version 5.1
[CmdletBinding()]
param([switch]$Present, [string]$Binary = '', [string]$ReportDirectory = '')
$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) { throw 'Windows required.' }
if (-not $Binary) { $Binary = Join-Path $PSScriptRoot 'frontier-build/x86_64-pc-windows-msvc/release/victory.exe' }
if (-not (Test-Path -LiteralPath $Binary -PathType Leaf)) { throw 'Build Frontier first.' }
$Binary = (Resolve-Path -LiteralPath $Binary).ProviderPath
if (-not $ReportDirectory) { $ReportDirectory = Join-Path $env:LOCALAPPDATA 'Frontier/reports' }
New-Item -ItemType Directory -Path $ReportDirectory -Force | Out-Null
$report = Join-Path $ReportDirectory ('gpu-' + [guid]::NewGuid().ToString('N') + '.log')
$arguments = @('upscaler-check','--device')
if ($Present) { $arguments += '--present' }
$old = $ErrorActionPreference
try {
    $ErrorActionPreference = 'Continue'
    & $Binary @arguments 2>&1 | Tee-Object -FilePath $report
    $code = $LASTEXITCODE
} finally { $ErrorActionPreference = $old }
Write-Host ('Probe log: ' + $report)
if ($code -ne 0) { throw ('GPU probe exited with code ' + $code) }
Write-Host 'Probe exited successfully. Inspect feature-level and upscaler results; exit code alone is not a capability guarantee.'
