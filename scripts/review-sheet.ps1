# Tamado Modular Visual Review Stand v2 (hidden-desktop safe, zero windows on screen).
# Renders parts via Tamado_Stage6Tests --sheet on a hidden desktop, then composes 4 sharp sheets:
#   build/review/sheet-popup.png
#   build/review/sheet-capsule.png
#   build/review/sheet-overlays.png
#   build/review/sheet-settings.png
param(
    [switch]$NoRender,
    [ValidateSet('All','Popup','Capsule','Overlays','Settings')]
    [string]$Only = 'All',
    [ValidateSet('ru','en')]
    [string]$Lang = 'ru'
)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$reviewDir = if ($Lang -eq 'en') { Join-Path $repoRoot 'build/review/en' } else { Join-Path $repoRoot 'build/review' }
$parts = Join-Path $reviewDir 'parts'

if (!$NoRender) {
    if (Test-Path $parts) { Remove-Item -Recurse -Force $parts }
    New-Item -ItemType Directory -Force $reviewDir | Out-Null
    & (Join-Path $PSScriptRoot 'run-hidden-ui.ps1') -Mode Sheet -Lang $Lang -OutputLog (Join-Path $reviewDir 'sheet.log') | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Get-Content (Join-Path $reviewDir 'sheet.log') -Tail 30
        exit $LASTEXITCODE
    }
}

Add-Type -AssemblyName System.Drawing
function LoadImg([string]$name) {
    $p = Join-Path $parts $name
    if (Test-Path $p) { [Drawing.Image]::FromFile($p) } else { $null }
}

function DrawWallpaper($g, [Drawing.Rectangle]$r, [bool]$dark) {
    $c1 = if ($dark) { [Drawing.Color]::FromArgb(255,15,19,36) } else { [Drawing.Color]::FromArgb(255,212,223,242) }
    $c2 = if ($dark) { [Drawing.Color]::FromArgb(255,46,38,88) } else { [Drawing.Color]::FromArgb(255,244,225,214) }
    $lin = [Drawing.Drawing2D.LinearGradientBrush]::new($r, $c1, $c2, 32.0)
    $g.FillRectangle($lin, $r); $lin.Dispose()
    $blobs = if ($dark) {
        @(@(0.16,0.28,0.52,[Drawing.Color]::FromArgb(145,86,112,235)),
          @(0.78,0.62,0.56,[Drawing.Color]::FromArgb(115,165,88,205)),
          @(0.50,0.95,0.48,[Drawing.Color]::FromArgb(95,38,150,195)))
    } else {
        @(@(0.20,0.30,0.50,[Drawing.Color]::FromArgb(145,148,188,255)),
          @(0.80,0.70,0.55,[Drawing.Color]::FromArgb(125,255,190,160)))
    }
    foreach ($b in $blobs) {
        $w = $r.Width * $b[2]; $h = $r.Height * $b[2] * 1.45
        $x = $r.X + $r.Width * $b[0] - $w / 2; $y = $r.Y + $r.Height * $b[1] - $h / 2
        $path = [Drawing.Drawing2D.GraphicsPath]::new()
        $path.AddEllipse([float]$x, [float]$y, [float]$w, [float]$h)
        $pg = [Drawing.Drawing2D.PathGradientBrush]::new($path)
        $pg.CenterColor = $b[3]
        $pg.SurroundColors = @([Drawing.Color]::FromArgb(0, $b[3].R, $b[3].G, $b[3].B))
        $g.FillPath($pg, $path); $pg.Dispose(); $path.Dispose()
    }
}

function RoundRect([float]$x,[float]$y,[float]$w,[float]$h,[float]$r) {
    $p = [Drawing.Drawing2D.GraphicsPath]::new(); $d = $r * 2
    $p.AddArc($x,$y,$d,$d,180,90)
    $p.AddArc($x+$w-$d,$y,$d,$d,270,90)
    $p.AddArc($x+$w-$d,$y+$h-$d,$d,$d,0,90)
    $p.AddArc($x,$y+$h-$d,$d,$d,90,90)
    $p.CloseFigure(); $p
}

function DrawPopupCard($g, $img, [int]$x, [int]$y, [bool]$dark, [bool]$solid) {
    if (!$img) { return }
    foreach ($s in @(@(18, 10, 24), @(10, 5, 36), @(4, 2, 48))) {
        $sp = RoundRect ($x - $s[0]/2) ($y + $s[1]) ($img.Width + $s[0]) ($img.Height + $s[0]/2) (14 + $s[0]/4)
        $sb = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb($(if ($dark) { $s[2] } else { [int]($s[2] * 0.50) }), 6, 8, 16))
        $g.FillPath($sb, $sp); $sb.Dispose(); $sp.Dispose()
    }
    if (!$solid) {
        $path = RoundRect $x $y $img.Width $img.Height 14
        $tint = if ($dark) { [Drawing.Color]::FromArgb(115, 16, 20, 34) } else { [Drawing.Color]::FromArgb(172, 242, 247, 255) }
        $b = [Drawing.SolidBrush]::new($tint); $g.FillPath($b, $path); $b.Dispose(); $path.Dispose()
    }
    $g.DrawImage($img, $x, $y, $img.Width, $img.Height)
}

function DrawLabel($g, [string]$text, [int]$x, [int]$y, [bool]$dark, [float]$size = 15) {
    $f = [Drawing.Font]::new('Segoe UI Semibold', $size)
    $c = if ($dark) { [Drawing.Color]::FromArgb(236, 246, 248, 255) } else { [Drawing.Color]::FromArgb(236, 20, 24, 34) }
    $b = [Drawing.SolidBrush]::new($c); $g.DrawString($text, $f, $b, $x, $y); $b.Dispose(); $f.Dispose()
}

function DrawTaskbarStrip($g, [int]$x, [int]$y, [int]$w, [int]$h, [bool]$dark) {
    $c = if ($dark) { [Drawing.Color]::FromArgb(228, 20, 22, 30) } else { [Drawing.Color]::FromArgb(232, 238, 242, 248) }
    $b = [Drawing.SolidBrush]::new($c); $g.FillRectangle($b, $x, $y, $w, $h); $b.Dispose()
    $line = [Drawing.Pen]::new($(if ($dark) { [Drawing.Color]::FromArgb(32,255,255,255) } else { [Drawing.Color]::FromArgb(28,20,30,50) }), 1)
    $g.DrawLine($line, $x, $y, $x + $w, $y); $line.Dispose()
}

$outputs = @()

# ---- 1. sheet-popup.png -----------------------------------------------------
if ($Only -eq 'All' -or $Only -eq 'Popup') {
    $darkRow1 = @(
        @('popup-dark-quiet.png',     'Тихое стекло · Segoe UI Var · Phosphor (тёмная)', $false, $true),
        @('popup-dark-liquid.png',    'Жидкое стекло · Onest · Phosphor (тёмная)', $false, $true),
        @('popup-dark-win11.png',     'Родной Win11 · Segoe UI Var (+5%) · Fluent', $false, $true),
        @('popup-dark-solid.png',     'Чистый сплошной · IBM Plex · Lucide + Микшер', $true, $true)
    )
    $darkRow2 = @(
        @('popup-dark-system.png',    'Режим «Компактно» · Сплит ИИ (5ч/Нед) + Система', $false, $true),
        @('popup-dark-large.png',     'Крупный текст (110%) · Onest · ноутбук', $false, $true),
        @('popup-dark-narrow340.png', 'Узкая 340 DIP · Крупный текст (110%) · Lucide', $false, $true),
        @('popup-dark-dpi96.png',     'Масштаб 100% (96 DPI) · IBM Plex Sans', $false, $true)
    )
    $lightRow = @(
        @('popup-light-quiet.png',    'Тихое стекло · Segoe UI Var (светлая / светлый фон)', $false, $false),
        @('popup-light-liquid.png',   'Жидкое стекло · Onest (светлая / светлый фон)', $false, $false),
        @('popup-light-win11.png',    'Родной Win11 · Segoe UI Var (светлая)', $false, $false),
        @('popup-light-solid.png',    'Чистый сплошной · IBM Plex + Микшер (светлая)', $true, $false)
    )
    $mixedRow = @(
        @('popup-light-quiet.png',    'Смешанная пара: Светлая Tamado на тёмном Windows', $false, $true,  $false),
        @('popup-light-liquid.png',   'Смешанная пара: Светлый Liquid на тёмном Windows', $false, $true,  $false),
        @('popup-dark-quiet.png',     'Смешанная пара: Тёмная Tamado на светлом Windows', $false, $false, $true),
        @('popup-dark-liquid.png',    'Смешанная пара: Тёмный Liquid на светлом Windows', $false, $false, $true)
    )

    $stage2Row = @(
        @('popup-dark-nodevices.png',  'v1.1 Этап 2: нет устройств → кнопка диагностики', $false, $true,  $true),
        @('popup-dark-receivers.png',  'v1.1 Этап 2: донгл 2.4 ГГц, DualSense, подсказка G435', $false, $true,  $true),
        @('popup-light-nodevices.png', 'v1.1 Этап 2: нет устройств (светлая)', $false, $false, $false),
        @('popup-light-receivers.png', 'v1.1 Этап 2: донглы и подсказка (светлая)', $false, $false, $false)
    )
    $stage3Row = @(
        @('popup-dark-wave2.png',         'v1.1 Этап 3: AirPods (Л · П · Кейс), гарнитуры, ROG', $false, $true,  $true),
        @('popup-dark-wave2-rich.png',    'v1.1 Этап 3: режим «Наглядно»', $false, $true,  $true),
        @('popup-dark-wave2-compact.png', 'v1.1 Этап 3: режим «Компактно»', $false, $true,  $true),
        @('popup-light-wave2.png',        'v1.1 Этап 3: AirPods и Волна 2 (светлая)', $false, $false, $false)
    )

    $imgs = @{}
    foreach ($row in @($darkRow1, $darkRow2, $lightRow, $mixedRow, $stage2Row, $stage3Row)) {
        foreach ($item in $row) {
            if (!$imgs.ContainsKey($item[0])) { $imgs[$item[0]] = LoadImg $item[0] }
        }
    }
    $colW = 680; $pad = 40; $W = $pad + 4 * $colW
    function RowHeight($row) {
        $m = ($row | ForEach-Object { $imgs[$_[0]] } | Where-Object { $_ } | ForEach-Object { $_.Height } | Measure-Object -Maximum).Maximum
        if (!$m) { return 0 } else { return [int]$m }
    }
    $hD1 = RowHeight $darkRow1; $hD2 = RowHeight $darkRow2; $hL1 = RowHeight $lightRow; $hM1 = RowHeight $mixedRow
    $hS2 = RowHeight $stage2Row
    $hS3 = RowHeight $stage3Row
    $darkH = 90 + $hD1 + 90 + $hD2 + 60
    $lightH = 90 + $hL1 + 60
    $mixedH = 90 + $hM1 + 60
    $stage2H = if ($hS2 -gt 0) { 90 + $hS2 + 60 } else { 0 }
    $stage3H = if ($hS3 -gt 0) { 90 + $hS3 + 60 } else { 0 }
    $bmp = [Drawing.Bitmap]::new($W, $darkH + $lightH + $mixedH + $stage2H + $stage3H)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.TextRenderingHint = 'AntiAliasGridFit'

    DrawWallpaper $g ([Drawing.Rectangle]::new(0, 0, $W, $darkH)) $true
    for ($i = 0; $i -lt $darkRow1.Count; $i++) {
        $it = $darkRow1[$i]; $im = $imgs[$it[0]]; if (!$im) { continue }
        $x = $pad + $i * $colW
        DrawLabel $g $it[1] $x 28 $true 13.5
        DrawPopupCard $g $im $x (76 + $hD1 - $im.Height) $true $it[2]
    }
    $y2 = 90 + $hD1 + 20
    for ($i = 0; $i -lt $darkRow2.Count; $i++) {
        $it = $darkRow2[$i]; $im = $imgs[$it[0]]; if (!$im) { continue }
        $x = $pad + $i * $colW
        DrawLabel $g $it[1] $x ($y2 + 16) $true 13.5
        DrawPopupCard $g $im $x ($y2 + 62) $true $it[2]
    }

    DrawWallpaper $g ([Drawing.Rectangle]::new(0, $darkH, $W, $lightH)) $false
    for ($i = 0; $i -lt $lightRow.Count; $i++) {
        $it = $lightRow[$i]; $im = $imgs[$it[0]]; if (!$im) { continue }
        $x = $pad + $i * $colW
        DrawLabel $g $it[1] $x ($darkH + 28) $false 13.5
        DrawPopupCard $g $im $x ($darkH + 76 + $hL1 - $im.Height) $false $it[2]
    }

    # Mixed Windows/Tamado theme pairs: left half dark wallpaper + light Tamado, right half light wallpaper + dark Tamado
    $yMix = $darkH + $lightH
    DrawWallpaper $g ([Drawing.Rectangle]::new(0, $yMix, [int]($W / 2), $mixedH)) $true
    DrawWallpaper $g ([Drawing.Rectangle]::new([int]($W / 2), $yMix, $W - [int]($W / 2), $mixedH)) $false
    for ($i = 0; $i -lt $mixedRow.Count; $i++) {
        $it = $mixedRow[$i]; $im = $imgs[$it[0]]; if (!$im) { continue }
        $x = $pad + $i * $colW
        $bgDark = [bool]$it[3]
        $popupDark = [bool]$it[4]
        DrawLabel $g $it[1] $x ($yMix + 28) $bgDark 13.0
        DrawPopupCard $g $im $x ($yMix + 76 + $hM1 - $im.Height) $popupDark $it[2]
    }

    if ($stage2H -gt 0) {
        $yS2 = $darkH + $lightH + $mixedH
        DrawWallpaper $g ([Drawing.Rectangle]::new(0, $yS2, [int]($W / 2), $stage2H)) $true
        DrawWallpaper $g ([Drawing.Rectangle]::new([int]($W / 2), $yS2, $W - [int]($W / 2), $stage2H)) $false
        for ($i = 0; $i -lt $stage2Row.Count; $i++) {
            $it = $stage2Row[$i]; $im = $imgs[$it[0]]; if (!$im) { continue }
            $x = $pad + $i * $colW
            DrawLabel $g $it[1] $x ($yS2 + 28) ([bool]$it[3]) 13.0
            DrawPopupCard $g $im $x ($yS2 + 76 + $hS2 - $im.Height) ([bool]$it[4]) $it[2]
        }
    }

    if ($stage3H -gt 0) {
        $yS3 = $darkH + $lightH + $mixedH + $stage2H
        DrawWallpaper $g ([Drawing.Rectangle]::new(0, $yS3, [int]($W * 3 / 4), $stage3H)) $true
        DrawWallpaper $g ([Drawing.Rectangle]::new([int]($W * 3 / 4), $yS3, $W - [int]($W * 3 / 4), $stage3H)) $false
        for ($i = 0; $i -lt $stage3Row.Count; $i++) {
            $it = $stage3Row[$i]; $im = $imgs[$it[0]]; if (!$im) { continue }
            $x = $pad + $i * $colW
            DrawLabel $g $it[1] $x ($yS3 + 28) ([bool]$it[3]) 13.0
            DrawPopupCard $g $im $x ($yS3 + 76 + $hS3 - $im.Height) ([bool]$it[4]) $it[2]
        }
    }

    $out = Join-Path $reviewDir 'sheet-popup.png'
    $bmp.Save($out, [Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    foreach ($im in $imgs.Values) { if ($im) { $im.Dispose() } }
    $outputs += $out
}

# ---- 2. sheet-capsule.png ---------------------------------------------------
if ($Only -eq 'All' -or $Only -eq 'Capsule') {
    $capRows = @(
        @(
            @('phosphor-296', 'Phosphor · Inter · 4 устр.'),
            @('lucide-296',   'Lucide · Onest · 4 устр.'),
            @('focus-only',   'Фокус 04:59 (микро-пилюля)'),
            @('focus-360',    'Фокус 24:15 + Не спать 1ч 20м')
        ),
        @(
            @('golos-240',    'Golos · AI-столбец'),
            @('plex-240',     'IBM Plex · Без подложки'),
            @('compact-192',  'Компактная 192 DIP'),
            @('single-340',   'Однострочная'),
            @('toast',        'Громкость')
        )
    )
    $W = 2480; $secH = 340; $mixH = 190
    $bmp = [Drawing.Bitmap]::new($W, $secH * 2 + $mixH)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.TextRenderingHint = 'AntiAliasGridFit'

    foreach ($sec in @(@('dark', 0, $true, 'Тёмная капсула · классическая тёмная панель задач'),
                       @('light', $secH, $false, 'Светлая капсула · классическая светлая панель задач'))) {
        $t = $sec[0]; $top = $sec[1]; $dark = $sec[2]
        DrawWallpaper $g ([Drawing.Rectangle]::new(0, $top, $W, $secH)) $dark
        DrawLabel $g ("Капсула Tamado · $($sec[3]) (150% DPI)") 36 ($top + 18) $dark 15
        for ($rIdx = 0; $rIdx -lt $capRows.Count; $rIdx++) {
            $ty = $top + 96 + $rIdx * 136
            DrawTaskbarStrip $g 0 $ty $W 74 $dark
            $cx = 36
            foreach ($item in $capRows[$rIdx]) {
                $im = LoadImg "capsule-$t-$($item[0]).png"
                if (!$im) { continue }
                DrawLabel $g $item[1] $cx ($ty - 32) $dark 12.5
                $g.DrawImage($im, $cx, $ty + [int]((74 - $im.Height) / 2), $im.Width, $im.Height)
                $cx += [Math]::Max($im.Width, 220) + 38
                $im.Dispose()
            }
            if ($rIdx -eq 0) {
                $tipIm = LoadImg "tooltip-$t.png"
                if ($tipIm) {
                    DrawLabel $g 'Кастомная подсказка (Tooltip)' $cx ($ty - 32) $dark 12.5
                    $g.DrawImage($tipIm, $cx, $ty + [int]((74 - $tipIm.Height) / 2), $tipIm.Width, $tipIm.Height)
                    $tipIm.Dispose()
                }
            }
        }
    }
    # Mixed taskbar combinations: light capsule on dark taskbar (left) and dark capsule on light taskbar (right)
    $mTop = $secH * 2
    DrawWallpaper $g ([Drawing.Rectangle]::new(0, $mTop, [int]($W / 2), $mixH)) $true
    DrawWallpaper $g ([Drawing.Rectangle]::new([int]($W / 2), $mTop, $W - [int]($W / 2), $mixH)) $false
    DrawTaskbarStrip $g 0 ($mTop + 84) ([int]($W / 2)) 74 $true
    DrawTaskbarStrip $g ([int]($W / 2)) ($mTop + 84) ($W - [int]($W / 2)) 74 $false
    DrawLabel $g 'Смешанная: светлая капсула на тёмной панели задач' 36 ($mTop + 20) $true 13.5
    $imLD = LoadImg 'capsule-light-phosphor-296.png'
    if ($imLD) { $g.DrawImage($imLD, 36, $mTop + 84 + [int]((74 - $imLD.Height) / 2), $imLD.Width, $imLD.Height); $imLD.Dispose() }
    $imLD2 = LoadImg 'capsule-light-golos-240.png'
    if ($imLD2) { $g.DrawImage($imLD2, 560, $mTop + 84 + [int]((74 - $imLD2.Height) / 2), $imLD2.Width, $imLD2.Height); $imLD2.Dispose() }
    DrawLabel $g 'Смешанная: тёмная капсула на светлой панели задач' ([int]($W / 2) + 36) ($mTop + 20) $false 13.5
    $imDL = LoadImg 'capsule-dark-phosphor-296.png'
    if ($imDL) { $g.DrawImage($imDL, [int]($W / 2) + 36, $mTop + 84 + [int]((74 - $imDL.Height) / 2), $imDL.Width, $imDL.Height); $imDL.Dispose() }
    $imDL2 = LoadImg 'capsule-dark-golos-240.png'
    if ($imDL2) { $g.DrawImage($imDL2, [int]($W / 2) + 560, $mTop + 84 + [int]((74 - $imDL2.Height) / 2), $imDL2.Width, $imDL2.Height); $imDL2.Dispose() }
    $out = Join-Path $reviewDir 'sheet-capsule.png'
    $bmp.Save($out, [Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    $outputs += $out
}

# ---- 3. sheet-overlays.png (ALL 7 native glass popovers, Dark & Light) ------
if ($Only -eq 'All' -or $Only -eq 'Overlays') {
    $ovItems = @(
        @('output',       'Клик: выбор аудиовыхода'),
        @('mic',          'Клик: выбор микрофона'),
        @('mixer',        'Клик: микшер приложений'),
        @('device',       'Клик: меню устройства'),
        @('ai',           'Клик: карточка ИИ-лимитов'),
        @('keep_awake',   'Клик: таймер «Не спать»'),
        @('focus',        'Клик: «Фокус» (выбор времени)'),
        @('focus_active', 'Клик: «Фокус» (идёт отсчёт)'),
        @('system',             'Клик: сводка «Система»'),
        @('focus_toast',        'Уведомление: фокус завершён'),
        @('update_toast',       'Уведомление: новая версия (стекло)'),
        @('update_toast_solid', 'Уведомление: новая версия (CleanSolid)'),
        @('crash_toast',        'Уведомление: журнал после сбоя'),
        @('battery_low_toast',  'Уведомление: низкий заряд + прогноз'),
        @('battery_crit_toast', 'Уведомление: критический заряд 5%'),
        @('battery_full_toast', 'Уведомление: заряжено 100%'),
        @('ai_low_toast',       'Уведомление: ИИ-лимит почти исчерпан'),
        @('ai_recovered_toast', 'Уведомление: ИИ-лимит восстановился')
    )
    $ovImgs = @{}
    $maxW = 0; $maxH = 0
    foreach ($t in 'dark','light') {
        foreach ($it in $ovItems) {
            $key = "$t-$($it[0])"
            $im = LoadImg "overlay-$key.png"
            $ovImgs[$key] = $im
            if ($im) {
                if ($im.Width -gt $maxW) { $maxW = $im.Width }
                if ($im.Height -gt $maxH) { $maxH = $im.Height }
            }
        }
    }
    if ($maxW -gt 0 -and $maxH -gt 0) {
        $cols = 4; $rows = [int][Math]::Ceiling($ovItems.Count / $cols)
        $pad = 40; $gapX = 44; $gapY = 66; $headerH = 56
        $W = $pad * 2 + $cols * $maxW + ($cols - 1) * $gapX
        $secH = $headerH + $rows * ($maxH + $gapY) + 28
        $bmp = [Drawing.Bitmap]::new($W, $secH * 2)
        $g = [Drawing.Graphics]::FromImage($bmp)
        $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.TextRenderingHint = 'AntiAliasGridFit'

        foreach ($sec in @(@('dark', 0, $true, 'Нативное стеклянное мини-окно поповеров (тёмная тема)'),
                           @('light', $secH, $false, 'Нативное стеклянное мини-окно поповеров (светлая тема)'))) {
            $t = $sec[0]; $top = $sec[1]; $dark = $sec[2]
            DrawWallpaper $g ([Drawing.Rectangle]::new(0, $top, $W, $secH)) $dark
            DrawLabel $g $sec[3] $pad ($top + 18) $dark 16
            for ($i = 0; $i -lt $ovItems.Count; $i++) {
                $col = $i % $cols; $row = [int][Math]::Floor($i / $cols)
                $x = $pad + $col * ($maxW + $gapX)
                $y = $top + $headerH + $row * ($maxH + $gapY) + 34
                $im = $ovImgs["$t-$($ovItems[$i][0])"]
                DrawLabel $g $ovItems[$i][1] $x ($y - 28) $dark 13.5
                if ($im) { DrawPopupCard $g $im $x $y $dark $false }
            }
        }
        $out = Join-Path $reviewDir 'sheet-overlays.png'
        $bmp.Save($out, [Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        $outputs += $out
    }
    foreach ($im in $ovImgs.Values) { if ($im) { $im.Dispose() } }
}

# ---- 4. sheet-settings.png (ALL 6 tabs, Dark & Light) -----------------------
if ($Only -eq 'All' -or $Only -eq 'Settings') {
    $tabs = @(
        @('appearance', 'Внешний вид'),
        @('capsule',    'Капсула'),
        @('popup',      'Панель'),
        @('devices',    'Устройства'),
        @('quotas',     'ИИ-лимиты'),
        @('general',    'Общее')
    )
    $loaded = @{}
    $maxW = 0; $maxH = 0
    foreach ($t in 'dark','light') {
        foreach ($tab in $tabs) {
            $key = "$t-$($tab[0])"
            $im = LoadImg "settings-$key.png"
            $loaded[$key] = $im
            if ($im) {
                if ($im.Width -gt $maxW) { $maxW = $im.Width }
                if ($im.Height -gt $maxH) { $maxH = $im.Height }
            }
        }
    }
    $extras = @(
        @('settings-dark-hotkeys.png',         'Общее · Горячие клавиши (тёмная)'),
        @('settings-light-hotkeys.png',        'Общее · Горячие клавиши (светлая)'),
        @('settings-extra-cputemp-missing.png',       'Общее · Датчик ЦП не найден + ссылки (тёмная)'),
        @('settings-extra-cputemp-missing-light.png', 'Общее · Датчик ЦП не найден + ссылки (светлая)'),
        @('settings-extra-updates-avail.png',  'Общее · Доступно обновление + кнопка слева'),
        @('settings-extra-devices-bottom.png', 'Устройства · Отчёт о совместимости'),
        @('settings-extra-hwreport.png',       'Окно отчёта совместимости (тёмная)'),
        @('settings-extra-hwreport-light.png', 'Окно отчёта совместимости (светлая)'),
        @('settings-extra-hwreport-tech.png',  'Отчёт · Технические данные (JSON)'),
        @('settings-extra-search.png',         'Живой поиск («микрофон»)'),
        @('settings-extra-customslot.png',     'Панель · Своя программа и 18 иконок'),
        @('settings-extra-narrow110.png',      'Узкое окно 760×540 · Текст 110% + сброс')
    )
    $extraLoaded = @()
    $extraMaxH = 0
    foreach ($ex in $extras) {
        $im = LoadImg $ex[0]
        $extraLoaded += ,(@($im, $ex[1]))
        if ($im -and $im.Height -gt $extraMaxH) { $extraMaxH = $im.Height }
    }
    if ($maxW -gt 0 -and $maxH -gt 0) {
        $cols = 3; $gapX = 36; $gapY = 64; $pad = 36; $headerH = 54
        $W = $pad * 2 + $cols * $maxW + ($cols - 1) * $gapX
        $blockH = $headerH + 2 * ($maxH + $gapY) + 20
        $extraRows = [int][Math]::Ceiling($extraLoaded.Count / $cols)
        $extraBlockH = if ($extraMaxH -gt 0) { $headerH + $extraRows * ($extraMaxH + $gapY) + 20 } else { 0 }
        $bmp = [Drawing.Bitmap]::new($W, $blockH * 2 + $extraBlockH)
        $g = [Drawing.Graphics]::FromImage($bmp)
        $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.TextRenderingHint = 'AntiAliasGridFit'

        foreach ($sec in @(@('dark', 0, $true, 'Настройки · все 6 вкладок (тёмная тема)'),
                           @('light', $blockH, $false, 'Настройки · все 6 вкладок (светлая тема)'))) {
            $t = $sec[0]; $top = $sec[1]; $dark = $sec[2]
            $bg = [Drawing.SolidBrush]::new($(if ($dark) { [Drawing.Color]::FromArgb(255, 16, 18, 24) } else { [Drawing.Color]::FromArgb(255, 228, 232, 240) }))
            $g.FillRectangle($bg, 0, $top, $W, $blockH); $bg.Dispose()
            DrawLabel $g $sec[3] $pad ($top + 18) $dark 16
            for ($i = 0; $i -lt $tabs.Count; $i++) {
                $col = $i % $cols; $row = [int][Math]::Floor($i / $cols)
                $x = $pad + $col * ($maxW + $gapX)
                $y = $top + $headerH + $row * ($maxH + $gapY) + 32
                $im = $loaded["$t-$($tabs[$i][0])"]
                DrawLabel $g $tabs[$i][1] $x ($y - 28) $dark 13
                if ($im) { $g.DrawImage($im, $x, $y, $im.Width, $im.Height) }
            }
        }
        if ($extraBlockH -gt 0) {
            $top = $blockH * 2
            $bg = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255, 16, 18, 24))
            $g.FillRectangle($bg, 0, $top, $W, $extraBlockH); $bg.Dispose()
            DrawLabel $g 'Настройки · горячие клавиши и краевые состояния (поиск, слот программы, 760×540 + 110%)' $pad ($top + 18) $true 16
            for ($i = 0; $i -lt $extraLoaded.Count; $i++) {
                $im = $extraLoaded[$i][0]; $lbl = $extraLoaded[$i][1]
                $col = $i % $cols; $row = [int][Math]::Floor($i / $cols)
                $x = $pad + $col * ($maxW + $gapX)
                $y = $top + $headerH + $row * ($extraMaxH + $gapY) + 32
                DrawLabel $g $lbl $x ($y - 28) $true 13
                if ($im) { $g.DrawImage($im, $x, $y, $im.Width, $im.Height) }
            }
        }
        $out = Join-Path $reviewDir 'sheet-settings.png'
        $bmp.Save($out, [Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        $outputs += $out
    }
    foreach ($im in $loaded.Values) { if ($im) { $im.Dispose() } }
    foreach ($ex in $extraLoaded) { if ($ex[0]) { $ex[0].Dispose() } }
}

foreach ($o in $outputs) { Write-Output $o }
