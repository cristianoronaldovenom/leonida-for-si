$p = Join-Path $PSScriptRoot 'leonida\crates\leonida-hle\src\modules\lifecycle.rs'
$t = [IO.File]::ReadAllText($p) -replace "`r`n", "`n"
$start = '/// A console title sizes its window to its render target ('
$end = "`n#[cfg(test)]`nfn parse_window_limit"
$i = $t.IndexOf($start); $j = $t.IndexOf($end)
if ($i -lt 0 -or $j -lt 0 -or $j -le $i) { throw 'bounds' }
$new = @(
'/// A console title sizes its window to its render target (',
'/// the title: 3840x2160 on a Series X), which can exceed the host''s screen.',
'/// A top-level window is instead given the size the picture will be shown at',
'/// (`leonida_gpu::window`: the monitor for a covering mode, else the chosen',
'/// output size or the render size capped to the monitor, and',
'/// `LEONIDA_WINDOW_MAX`), and centred, or put at the monitor''s corner for a',
'/// covering mode. What it shows is scaled to it.',
'fn fit(parent: HWND, x: i32, y: i32, width: i32, height: i32) -> (i32, i32, i32, i32) {',
'    if parent.is_null() && width >= 320 && height >= 200 {',
'        ensure_dpi_aware();',
'    }',
'    let mut area = RECT::default();',
'    // SAFETY: `area` receives the primary monitor''s work area.',
'    let known =',
'        unsafe { wm::SystemParametersInfoW(wm::SPI_GETWORKAREA, 0, (&raw mut area).cast(), 0) };',
'    if !parent.is_null() || known == 0 || width <= 0 || height <= 0 {',
'        return (x, y, width, height);',
'    }',
'    let monitor = (',
'        (area.right - area.left).max(1) as u32,',
'        (area.bottom - area.top).max(1) as u32,',
'    );',
'    let spec = leonida_gpu::window::spec();',
'    let (w, h) = spec.client((width as u32, height as u32), monitor);',
'    let (w, h) = (w as i32, h as i32);',
'    if (w, h) != (width, height) {',
'        tracing::info!(',
'            width,',
'            height,',
'            to = ?(w, h),',
'            mode = ?spec.mode,',
'            output = ?spec.output,',
'            "title window placed for the screen"',
'        );',
'    }',
'    if spec.mode.covers() {',
'        return (area.left, area.top, w, h);',
'    }',
'    if (w, h) != (width, height) || (x == 0 && y == 0 && width >= 320 && height >= 200) {',
'        let left = area.left + (area.right - area.left - w) / 2;',
'        let top = area.top + (area.bottom - area.top - h) / 2;',
'        return (left, top, w, h);',
'    }',
'    (x, y, w, h)',
'}',
''
) -join "`n"
$t = $t.Substring(0, $i) + $new + $t.Substring($j + 1)
[IO.File]::WriteAllText($p, ($t -replace "`n", "`r`n"), (New-Object Text.UTF8Encoding($false)))
'ok'
