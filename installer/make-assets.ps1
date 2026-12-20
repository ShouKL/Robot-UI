# Generates the branded WizardImageFile / WizardSmallImageFile for Robot-UI.
# Run from the repository root:
#   pwsh -NoProfile -File installer\make-assets.ps1
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
$assetDir = Join-Path $PSScriptRoot 'assets'
New-Item -ItemType Directory -Force -Path $assetDir | Out-Null

function New-RoundedRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

function Draw-Centered($g, [string]$text, $font, $brush, [float]$y, [float]$width) {
    $s = $g.MeasureString($text, $font)
    $x = ($width - $s.Width) / 2.0
    $g.DrawString($text, $font, $brush, $x, $y)
}

# ---------------------------------------------------------------------------
# Large left-side brand panel (164:314 aspect ratio, 2.5x for 100% DPI).
# ---------------------------------------------------------------------------
$w = 410; $h = 785
$bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit

$rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
$bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
    $rect,
    [System.Drawing.Color]::FromArgb(255, 5, 17, 31),
    [System.Drawing.Color]::FromArgb(255, 8, 30, 52),
    90.0)
$blend = New-Object System.Drawing.Drawing2D.ColorBlend(3)
$blend.Colors = @(
    [System.Drawing.Color]::FromArgb(255, 5, 17, 31),
    [System.Drawing.Color]::FromArgb(255, 10, 39, 64),
    [System.Drawing.Color]::FromArgb(255, 5, 18, 33))
$blend.Positions = @(0.0, 0.58, 1.0)
$bg.InterpolationColors = $blend
$g.FillRectangle($bg, $rect)

# Soft glows behind the logo and in the lower corner.
$glowCyan = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(46, 20, 151, 188))
$g.FillEllipse($glowCyan, -135, 110, 410, 410)
$glowPurple = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(46, 121, 54, 177))
$g.FillEllipse($glowPurple, 150, 280, 390, 390)
$glowGold = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(30, 240, 176, 67))
$g.FillEllipse($glowGold, -160, 500, 330, 330)

# Thin vertical accent line and corners add structure without clutter.
$accent = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(115, 86, 211, 232), 2)
$g.DrawLine($accent, 42, 65, 42, 720)
$accent.Dispose()

# App logo.
$logo = [System.Drawing.Image]::FromFile((Join-Path $root 'asset\picture\Kernel.png'))
$logoRect = New-Object System.Drawing.RectangleF(108, 122, 194, 194)
$g.DrawImage($logo, $logoRect)
$logo.Dispose()

$white = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(247, 244, 251, 255))
$soft = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(205, 181, 208, 223))
$muted = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(160, 139, 172, 194))
$titleFont = New-Object System.Drawing.Font('Segoe UI', 42, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
$captionFont = New-Object System.Drawing.Font('Segoe UI', 13, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
$cnFont = New-Object System.Drawing.Font('Microsoft YaHei UI', 15, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
$versionFont = New-Object System.Drawing.Font('Segoe UI', 19, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)

Draw-Centered $g 'ROBOT-UI' $titleFont $white 344 $w
Draw-Centered $g 'ROBOT CONTROL & SIMULATION PLATFORM' $captionFont $muted 401 $w
Draw-Centered $g '机器人 · 配置 / 控制 / 仿真' $cnFont $soft 451 $w

# Version pill (reads ROBOTUI_VERSION from Version.h).
$verHeader = Get-Content (Join-Path $root 'Robot-UI\src\core\Version.h') -Raw
$appVer = if ($verHeader -match '#define\s+ROBOTUI_VERSION\s+"([^"]+)"') { $Matches[1] } else { '3.0.1' }
$pill = New-RoundedRect 155 525 100 42 21
$pillFill = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(225, 24, 117, 149))
$g.FillPath($pillFill, $pill)
$pillEdge = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(160, 103, 218, 235), 1.5)
$g.DrawPath($pillEdge, $pill)
Draw-Centered $g $appVer $versionFont $white 537 $w

# Feature line at the bottom.
$linePen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(70, 132, 183, 207), 1)
$g.DrawLine($linePen, 62, 676, 348, 676)
Draw-Centered $g 'PLUGINS  ·  TELEMETRY  ·  SIMULATOR' $captionFont $muted 696 $w
Draw-Centered $g 'WINDOWS  x64' $captionFont $muted 728 $w

$largePath = Join-Path $assetDir 'wizard-large.png'
$bmp.Save($largePath, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()

# ---------------------------------------------------------------------------
# Square header logo for content pages (160 px; the 100% area is ~58 px).
# ---------------------------------------------------------------------------
$small = New-Object System.Drawing.Bitmap(160, 160, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$sg = [System.Drawing.Graphics]::FromImage($small)
$sg.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$sg.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$sg.Clear([System.Drawing.Color]::Transparent)
$logo = [System.Drawing.Image]::FromFile((Join-Path $root 'asset\picture\Kernel.png'))
$sg.DrawImage($logo, 0, 0, 160, 160)
$logo.Dispose(); $sg.Dispose()
$smallPath = Join-Path $assetDir 'wizard-small.png'
$small.Save($smallPath, [System.Drawing.Imaging.ImageFormat]::Png)
$small.Dispose()

Write-Output "generated $largePath"
Write-Output "generated $smallPath"
