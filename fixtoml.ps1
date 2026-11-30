$p = Join-Path $PSScriptRoot 'leonida\leonida.example.toml'
$t = [IO.File]::ReadAllText($p) -replace "`r`n", "`n"
$old = "# card_rehash_runs = true      # LEONIDA_CARD_REHASH_RUNS`n"
if (([regex]::Matches($t, [regex]::Escape($old))).Count -ne 1) { throw 'anchor' }
$ins = @(
'',
'# The window and how large the picture is shown. The game keeps drawing at the',
'# console''s size; a smaller output is scaled up. Alt+Enter and WINDOW in F1',
'# change the mode while the game runs.',
'# window_mode = "0"            # LEONIDA_WINDOW_MODE: 0 (windowed) | 1 (borderless) | 2 (fullscreen)',
'# resolution = "native"        # LEONIDA_RESOLUTION: native | desktop | WIDTHxHEIGHT'
) -join "`n"
$t = $t.Replace($old, $old + $ins + "`n")
[IO.File]::WriteAllText($p, ($t -replace "`n", "`r`n"), (New-Object Text.UTF8Encoding($false)))
'ok'
