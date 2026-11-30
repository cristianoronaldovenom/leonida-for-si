$p = Join-Path $PSScriptRoot 'leonida\crates\leonida-gpu\src\menu.rs'
$t = [IO.File]::ReadAllText($p) -replace "`r`n", "`n"
$old = @('                "LEONIDA_PANEL",','                "LEONIDA_FRAME_INTERVAL_US"') -join "`n"
$new = @('                "LEONIDA_PANEL",','                "LEONIDA_WINDOW_MODE",','                "LEONIDA_FRAME_INTERVAL_US"') -join "`n"
$n = ([regex]::Matches($t, [regex]::Escape($old))).Count
if ($n -ne 1) { throw "match $n" }
$t = $t.Replace($old, $new)
[IO.File]::WriteAllText($p, ($t -replace "`n", "`r`n"), (New-Object Text.UTF8Encoding($false)))
'ok'
