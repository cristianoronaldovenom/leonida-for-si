$p = Join-Path $PSScriptRoot 'leonida\crates\leonida-hle\src\modules\lifecycle.rs'
$t = [IO.File]::ReadAllText($p)
$one = "if message == wm::WM_SYSCOMMAND {"
"count one: " + ([regex]::Matches($t, [regex]::Escape($one))).Count
$two = @('        if message == wm::WM_SYSCOMMAND {','            COMMANDS.with(|c| c.borrow_mut().push(wparam & 0xFFF0));') -join "`n"
"count two: " + ([regex]::Matches($t, [regex]::Escape($two))).Count
"idx: " + $t.IndexOf($two)
