# Generates assets\PerfTray.ico: the letter P drawn with PerfTray's own bars.
#
# Same palette and warning zone as the tray icon (cpp\src\main.cpp Render(), dotnet\src\BarIcon.cs):
# 8 bars of 2 pixel rows each, top to bottom, growing left to right, the last 3 columns
# blending toward red. Unlike the tray icon, each pixel row of the 16 x 16 master has its own
# length, so the P's bowl gets rounded corners; its right edge sits in the warning zone and
# turns red. Transparent background (no track) so the letter reads clearly.
#
# Usage: powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1 [-Preview <png>]

param(
    [string]$Out = (Join-Path $PSScriptRoot '..\assets\PerfTray.ico'),
    [string]$Preview
)

Add-Type -AssemblyName System.Drawing

$BarColors = 0x4CD964, 0x1F8F3A, 0xFFB03A, 0xC86A00, 0xD08CFF, 0x8A3FD1, 0x5AB8FF, 0x1F6FD0
$Red = 0xFF3030
# The P, one length per pixel row of the 16 x 16 master (in sixteenths of the width):
# a bowl with rounded corners over rows 0-7, a 6-wide stem over rows 8-15.
$RowLengths = 14, 15, 16, 16, 16, 16, 15, 14, 6, 6, 6, 6, 6, 6, 6, 6
$Sizes = 16, 20, 24, 32, 48, 256

function Round-Away([double]$v) { [int][math]::Round($v, [MidpointRounding]::AwayFromZero) }

function Blend([int]$a, [int]$b, [double]$t) {
    $out = 0
    foreach ($sh in 0, 8, 16) {
        $x = ($a -shr $sh) -band 0xFF; $z = ($b -shr $sh) -band 0xFF
        $out = $out -bor ((Round-Away ($x + ($z - $x) * $t)) -shl $sh)
    }
    $out
}

# Returns n*n ARGB pixels (top-down) as [int[]] (0xAARRGGBB; PowerShell hex literals are signed).
function Render-P([int]$n) {
    $px = New-Object 'int[]' ($n * $n)
    $step = [math]::Max(1, [math]::Floor($n / 16))   # warning-zone column width
    $zoneStart = $n - 3 * $step
    for ($y = 0; $y -lt $n; $y++) {
        $m = [math]::Floor($y * 16 / $n)             # row of the 16 x 16 master
        $bar = [math]::Floor($m / 2)                 # 2 master rows per bar: its colour
        $w = Round-Away ($RowLengths[$m] / 16.0 * $n)
        for ($x = 0; $x -lt $w; $x++) {
            if ($x -lt $zoneStart) { $c = $BarColors[$bar] }
            else { $c = Blend $BarColors[$bar] $Red (([math]::Floor(($x - $zoneStart) / $step) + 1) / 3.0) }
            $px[$y * $n + $x] = [int](0xFF000000 -bor $c)
        }
    }
    , $px
}

function To-Bitmap([int[]]$px, [int]$n) {
    $bmp = New-Object System.Drawing.Bitmap $n, $n, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $data = $bmp.LockBits((New-Object System.Drawing.Rectangle 0, 0, $n, $n), 'WriteOnly', $bmp.PixelFormat)
    $ints = New-Object 'int[]' ($n * $n)
    for ($k = 0; $k -lt $ints.Length; $k++) { $ints[$k] = [BitConverter]::ToInt32([BitConverter]::GetBytes($px[$k]), 0) }
    [Runtime.InteropServices.Marshal]::Copy($ints, 0, $data.Scan0, $ints.Length)
    $bmp.UnlockBits($data)
    $bmp
}

# 32-bpp DIB icon image: BITMAPINFOHEADER, bottom-up BGRA, empty AND mask (alpha is used).
function Dib-Bytes([int[]]$px, [int]$n) {
    $ms = New-Object IO.MemoryStream
    $bw = New-Object IO.BinaryWriter $ms
    $maskRow = [math]::Floor(($n + 31) / 32) * 4
    $bw.Write([int]40); $bw.Write([int]$n); $bw.Write([int]($n * 2)); $bw.Write([int16]1); $bw.Write([int16]32)
    $bw.Write([int]0); $bw.Write([int]($n * $n * 4 + $maskRow * $n)); $bw.Write([int]0); $bw.Write([int]0); $bw.Write([int]0); $bw.Write([int]0)
    for ($y = $n - 1; $y -ge 0; $y--) { for ($x = 0; $x -lt $n; $x++) { $bw.Write([int]$px[$y * $n + $x]) } }
    $bw.Write((New-Object 'byte[]' ($maskRow * $n)))
    $bw.Flush(); $ms.ToArray()
}

function Png-Bytes([int[]]$px, [int]$n) {
    $bmp = To-Bitmap $px $n
    $ms = New-Object IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    $ms.ToArray()
}

$images = foreach ($n in $Sizes) {
    $px = Render-P $n
    # PNG for 256 (standard for large icons); uncompressed DIB for the small sizes, which every loader reads.
    [pscustomobject]@{ Size = $n; Bytes = $(if ($n -ge 256) { Png-Bytes $px $n } else { Dib-Bytes $px $n }) }
}

$OutFull = [IO.Path]::GetFullPath($Out)
New-Item -ItemType Directory -Force (Split-Path $OutFull) | Out-Null
$fs = [IO.File]::Create($OutFull)
$bw = New-Object IO.BinaryWriter $fs
$bw.Write([int16]0); $bw.Write([int16]1); $bw.Write([int16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($img in $images) {
    $d = $(if ($img.Size -ge 256) { 0 } else { $img.Size })
    $bw.Write([byte]$d); $bw.Write([byte]$d); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([int16]1); $bw.Write([int16]32); $bw.Write([int]$img.Bytes.Length); $bw.Write([int]$offset)
    $offset += $img.Bytes.Length
}
foreach ($img in $images) { $bw.Write([byte[]]$img.Bytes) }
$bw.Close()
"Wrote $OutFull ($((Get-Item $OutFull).Length) bytes, sizes $($Sizes -join ', '))"

if ($Preview) {
    # 16 px at 10x on a dark and a light tile, then 48 and 256 (scaled to 160) on the same tiles.
    $tile = 160; $pad = 20; $w = 3 * 2 * ($tile + 2 * $pad); $h = $tile + 2 * $pad
    $sheet = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($sheet)
    $g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
    $col = 0
    foreach ($n in 16, 48, 256) {
        $bmp = To-Bitmap (Render-P $n) $n
        foreach ($bg in [System.Drawing.Color]::FromArgb(0x20, 0x20, 0x20), [System.Drawing.Color]::FromArgb(0xEE, 0xEE, 0xEE)) {
            $x0 = $col * ($tile + 2 * $pad)
            $b = New-Object System.Drawing.SolidBrush $bg
            $g.FillRectangle($b, $x0, 0, $tile + 2 * $pad, $h); $b.Dispose()
            $g.DrawImage($bmp, (New-Object System.Drawing.Rectangle ($x0 + $pad), $pad, $tile, $tile))
            $col++
        }
        $bmp.Dispose()
    }
    $g.Dispose()
    $sheet.Save([IO.Path]::GetFullPath($Preview), [System.Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
    "Preview: $Preview"
}
