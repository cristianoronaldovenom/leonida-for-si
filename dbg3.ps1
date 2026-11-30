$p = Join-Path $PSScriptRoot 'leonida\crates\leonida-hle\src\modules\lifecycle.rs'
$t = ([IO.File]::ReadAllText($p) -replace "`r`n", "`n")
$two = @('        if message == wm::WM_SYSCOMMAND {','            COMMANDS.with(|c| c.borrow_mut().push(wparam & 0xFFF0));') -join "`n"
"count: " + ([regex]::Matches($t, [regex]::Escape($two))).Count
$i = $t.IndexOf("if message == wm::WM_SYSCOMMAND {")
"after: " + ($t.Substring($i, 90) -replace "`n","<LF>" -replace "`r","<CR>" -replace "`t","<TAB>")
