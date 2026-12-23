[CmdletBinding()]
param([string]$Output = (Join-Path (Split-Path $PSScriptRoot -Parent) 'launcher\assets'))
# Draws the launcher's icon: a graphite rev counter in first gear, with the amber ring and the lamp in
# its square corner, as in the launcher itself. Writes GRID1VR.ico (16 to 256) and GRID1VR.png (512).
# Nothing in it comes from the game. Run with pwsh; the results are kept in the repository.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore, WindowsBase

function New-Brush([int]$Rgb, [int]$Alpha = 255) {
    $brush = [Windows.Media.SolidColorBrush]::new([Windows.Media.Color]::FromArgb($Alpha, ($Rgb -shr 16) -band 255, ($Rgb -shr 8) -band 255, $Rgb -band 255))
    $brush.Freeze()
    $brush
}
function New-Point([double]$X, [double]$Y) { [Windows.Point]::new($X, $Y) }
$clockwise = [Windows.Media.SweepDirection]::Clockwise

# The icon at one size, as a 32-bit bitmap with straight alpha.
function New-Picture([int]$Size) {
    $visual = [Windows.Media.DrawingVisual]::new()
    $dc = $visual.RenderOpen()
    $s = [double]$Size
    $small = $Size -lt 40
    $r = $s / 2 - [Math]::Max(0.5, $s * 0.02)
    $m = $s / 2

    # The disc, with its lower right corner drawn out square.
    $corner = $s * 0.07
    $disc = [Windows.Media.StreamGeometry]::new()
    $g = $disc.Open()
    $g.BeginFigure((New-Point ($m + $r) $m), $true, $true)
    $g.LineTo((New-Point ($m + $r) ($m + $r - $corner)), $true, $true)
    $g.ArcTo((New-Point ($m + $r - $corner) ($m + $r)), [Windows.Size]::new($corner, $corner), 0, $false, $clockwise, $true, $true)
    $g.LineTo((New-Point $m ($m + $r)), $true, $true)
    $g.ArcTo((New-Point ($m + $r) $m), [Windows.Size]::new($r, $r), 0, $true, $clockwise, $true, $true)
    $g.Close()
    $face = [Windows.Media.LinearGradientBrush]::new([Windows.Media.Color]::FromRgb(0x3A, 0x3C, 0x33), [Windows.Media.Color]::FromRgb(0x17, 0x18, 0x12), 90)
    $rim = [Windows.Media.Pen]::new((New-Brush 0x7D7F68), [Math]::Max(1, $s * 0.018))
    $dc.DrawGeometry($face, $rim, $disc)

    # The ring: from the lower left over the top, filled to about two thirds.
    $ring = $r * $(if ($small) { 0.74 } else { 0.78 })
    $width = $s * $(if ($small) { 0.115 } else { 0.085 })
    $on = { param($Share, $Radius) $a = (140 + 260 * $Share) * [Math]::PI / 180; New-Point ($m + $Radius * [Math]::Cos($a)) ($m + $Radius * [Math]::Sin($a)) }
    $arc = {
        param($From, $To, $Pen)
        $path = [Windows.Media.StreamGeometry]::new()
        $c = $path.Open()
        $c.BeginFigure((& $on $From $ring), $false, $false)
        $c.ArcTo((& $on $To $ring), [Windows.Size]::new($ring, $ring), 0, (($To - $From) * 260 -gt 180), $clockwise, $true, $false)
        $c.Close()
        $dc.DrawGeometry($null, $Pen, $path)
    }
    & $arc 0 1 ([Windows.Media.Pen]::new((New-Brush 0x5E5738), $width))
    & $arc 0 0.7 ([Windows.Media.Pen]::new((New-Brush 0xF2B31B), $width))
    if ($Size -ge 64) {
        foreach ($i in 0..12) {
            $share = $i / 12
            $pen = [Windows.Media.Pen]::new((New-Brush $(if ($share -le 0.7) { 0xF2B31B } else { 0x5E5738 })), $s * 0.012)
            $dc.DrawLine($pen, (& $on $share ($ring - $width * 0.9)), (& $on $share ($ring - $width * 1.6)))
        }
    }

    # First gear.
    $high = $s * $(if ($small) { 0.40 } else { 0.36 })
    $stroke = $high * $(if ($small) { 0.32 } else { 0.27 })
    $left = $m - $stroke * 0.18
    $top = $m - $high / 2
    $figure = [Windows.Media.StreamGeometry]::new()
    $g = $figure.Open()
    $g.BeginFigure((New-Point ($left + $stroke) $top), $true, $true)
    foreach ($p in @(@(1, 1), @(0, 1), @(0, 0.36), @(-0.82, 0.50), @(-0.82, 0.245), @(0, 0))) {
        $g.LineTo((New-Point ($left + $stroke * $p[0]) ($top + $high * $p[1])), $true, $false)
    }
    $g.Close()
    $dc.DrawGeometry((New-Brush 0xF3F6DA), $null, $figure)

    # The lamp.
    $at = New-Point ($m + $r - $s * 0.125) ($m + $r - $s * 0.125)
    $lamp = $s * $(if ($small) { 0.085 } else { 0.062 })
    if ($Size -ge 48) { $dc.DrawEllipse((New-Brush 0x86D65A 70), $null, $at, $lamp * 1.7, $lamp * 1.7) }
    $dc.DrawEllipse((New-Brush 0x86D65A), $null, $at, $lamp, $lamp)
    $dc.Close()

    $target = [Windows.Media.Imaging.RenderTargetBitmap]::new($Size, $Size, 96, 96, [Windows.Media.PixelFormats]::Pbgra32)
    $target.Render($visual)
    [Windows.Media.Imaging.FormatConvertedBitmap]::new($target, [Windows.Media.PixelFormats]::Bgra32, $null, 0)
}

function Get-Png($Picture) {
    $encoder = [Windows.Media.Imaging.PngBitmapEncoder]::new()
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($Picture))
    $stream = [IO.MemoryStream]::new()
    $encoder.Save($stream)
    , $stream.ToArray()
}

# An uncompressed icon image: header, rows from the bottom up, and an empty mask (the alpha says it all).
function Get-Dib($Picture, [int]$Size) {
    $stride = $Size * 4
    $pixels = [byte[]]::new($stride * $Size)
    $Picture.CopyPixels($pixels, $stride, 0)
    $stream = [IO.MemoryStream]::new()
    $w = [IO.BinaryWriter]::new($stream)
    $w.Write([int]40); $w.Write([int]$Size); $w.Write([int]($Size * 2)); $w.Write([int16]1); $w.Write([int16]32)
    foreach ($zero in 1..6) { $w.Write([int]0) }
    for ($y = $Size - 1; $y -ge 0; $y--) { $w.Write($pixels, $y * $stride, $stride) }
    $w.Write([byte[]]::new([int][Math]::Ceiling($Size / 32) * 4 * $Size))
    , $stream.ToArray()
}

New-Item -ItemType Directory -Force -Path $Output | Out-Null
[IO.File]::WriteAllBytes((Join-Path $Output 'GRID1VR.png'), (Get-Png (New-Picture 512)))
$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$images = foreach ($size in $sizes) {
    $picture = New-Picture $size
    [pscustomobject]@{ Size = $size; Data = $(if ($size -eq 256) { Get-Png $picture } else { Get-Dib $picture $size }) }
}
$file = [IO.MemoryStream]::new()
$w = [IO.BinaryWriter]::new($file)
$w.Write([int16]0); $w.Write([int16]1); $w.Write([int16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($image in $images) {
    $side = [byte]($image.Size -band 255) # 0 stands for 256
    $w.Write($side); $w.Write($side); $w.Write([byte]0); $w.Write([byte]0); $w.Write([int16]1); $w.Write([int16]32)
    $w.Write([int]$image.Data.Length); $w.Write([int]$offset)
    $offset += $image.Data.Length
}
foreach ($image in $images) { $w.Write([byte[]]$image.Data) }
[IO.File]::WriteAllBytes((Join-Path $Output 'GRID1VR.ico'), $file.ToArray())
Get-Item (Join-Path $Output 'GRID1VR.*') | Select-Object Name, Length
