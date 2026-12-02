# Shared helpers for repair scripts; no side effects when dot-sourced.
function Resolve-RepairTarget {
    param([string]$SourceRoot, [string]$RelativePath, [string]$ScriptRoot)
    if ([string]::IsNullOrWhiteSpace($SourceRoot)) {
        $nested = Join-Path $ScriptRoot 'leonida'
        $SourceRoot = if (Test-Path -LiteralPath (Join-Path $nested 'Cargo.toml') -PathType Leaf) { $nested } else { $ScriptRoot }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $SourceRoot 'Cargo.toml') -PathType Leaf)) {
        throw 'Missing Cargo.toml. Pass -SourceRoot with the actual Rust checkout.'
    }
    $target = Join-Path $SourceRoot $RelativePath
    if (-not (Test-Path -LiteralPath $target -PathType Leaf)) { throw ('Missing source file: ' + $target) }
    return (Resolve-Path -LiteralPath $target).ProviderPath
}
function Read-RepairSource {
    param([string]$Path)
    $bytes = [IO.File]::ReadAllBytes($Path)
    $bom = $bytes.Length -ge 3 -and $bytes[0] -eq 239 -and $bytes[1] -eq 187 -and $bytes[2] -eq 191
    $offset = if ($bom) { 3 } else { 0 }
    $utf8 = New-Object System.Text.UTF8Encoding($false, $true)
    $raw = $utf8.GetString($bytes, $offset, $bytes.Length - $offset)
    $crlf = $raw.Contains(([string][char]13 + [char]10))
    $normalized = $raw.Replace(([string][char]13 + [char]10), [string][char]10)
    if ($normalized.Contains([string][char]13) -or ($crlf -and $raw.Replace(([string][char]13 + [char]10), '').Contains([string][char]10))) {
        throw 'Mixed or unsupported line endings. Normalize explicitly before applying a repair.'
    }
    return [pscustomobject]@{ Text=$normalized; Bom=$bom; CRLF=$crlf; OriginalHash=(Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }
}
function Write-RepairSource {
    param([string]$Path, $Source, [string]$Text, [switch]$CheckOnly)
    if ($CheckOnly) { Write-Host ('Dry run passed: ' + $Path); return }
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Source.OriginalHash) {
        throw 'Source changed during repair. Retry from the current version.'
    }
    if ($Source.CRLF) { $Text = $Text.Replace([string][char]10, ([string][char]13 + [char]10)) }
    $encoding = New-Object System.Text.UTF8Encoding([bool]$Source.Bom)
    $temp = $Path + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    $backup = $temp + '.bak'
    try {
        [IO.File]::WriteAllText($temp, $Text, $encoding)
        [IO.File]::Replace($temp, $Path, $backup)
        Write-Host ('Original backed up at: ' + $backup)
    } finally {
        if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Force }
    }
}
