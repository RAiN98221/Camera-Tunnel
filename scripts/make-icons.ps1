# Draws Camera Tunnel's icons and writes them as .ico files under assets\.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\make-icons.ps1
#
# Run it again only when the design changes; the .ico files are committed.
# It uses System.Drawing, which is part of Windows, so there is nothing to install.
#
# The design is the one signed off in docs\mockups\ui.html (function icon()):
# a plain outline with the state as a dot. The host icon is a camera, the VM
# icon is a screen. Each comes for a dark taskbar (white outline, "-on-dark")
# and a light one (dark outline, "-on-light"), in five states:
#   plain    no dot: for a title bar while there is no state to show
#   ready    blue dot
#   live     green dot
#   paused   amber dot and a slash
#   problem  red dot
# app.ico is the program icon shown in Explorer, in the Start menu and under
# Installed apps.

Add-Type -AssemblyName System.Drawing

$assets = Join-Path (Split-Path $PSScriptRoot -Parent) "assets"
$null = New-Item -ItemType Directory -Force $assets

$traySizes = 16, 20, 24, 32, 48      # 100%, 125%, 150%, 200% and 300% display scaling
$appSizes = 16, 20, 24, 32, 48, 64, 256
$oversample = 8                      # drawn this many times larger, then reduced, for clean edges

$inks = @{ "on-dark" = "#ffffff"; "on-light" = "#1a1a1a" }
$dots = @{ ready = "#2b88f0"; live = "#2db84d"; paused = "#f5a300"; problem = "#e5484d" }

function New-RoundedRect([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $path.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $path.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    $path
}

function New-Pen($color, [single]$width) {
    $pen = New-Object System.Drawing.Pen ($color, $width)
    $pen.StartCap = $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $pen
}

# Draws the outline in a 16 x 16 coordinate space, as the mockup does.
function Add-Glyph($g, [string]$side, $ink) {
    $pen = New-Pen $ink 1.2
    if ($side -eq "vm") {
        $g.DrawPath($pen, (New-RoundedRect 1.6 2.4 12.8 8.8 1.6))            # the screen
        $g.DrawLine($pen, [single]8, [single]11.2, [single]8, [single]13.5)  # its stand
        $g.DrawLine($pen, [single]5.2, [single]13.8, [single]10.8, [single]13.8)
        $g.DrawEllipse((New-Pen $ink 1.1), [single]6.1, [single]4.9, [single]3.8, [single]3.8)  # the camera's lens on it
    } else {
        $g.DrawPath($pen, (New-RoundedRect 1.1 4.1 9.3 7.8 1.8))             # the camera body
        $lens = New-Object System.Drawing.Drawing2D.GraphicsPath
        $lens.AddLines([System.Drawing.PointF[]]@(
            (New-Object System.Drawing.PointF 10.4, 7.1), (New-Object System.Drawing.PointF 14.5, 4.9),
            (New-Object System.Drawing.PointF 14.5, 11.1), (New-Object System.Drawing.PointF 10.4, 8.9)))
        $g.DrawPath($pen, $lens)
    }
}

# The slash and the dot. Each first clears a gap around itself so it stays
# readable where it crosses the outline.
function Add-State($g, [string]$state, $ink) {
    $clear = [System.Drawing.Color]::Transparent
    $copy = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
    $over = [System.Drawing.Drawing2D.CompositingMode]::SourceOver
    if ($state -eq "paused") {
        $g.CompositingMode = $copy
        $g.DrawLine((New-Object System.Drawing.Pen ($clear, 3)), [single]1.6, [single]13.9, [single]12.6, [single]2.4)
        $g.CompositingMode = $over
        $g.DrawLine((New-Pen $ink 1.2), [single]1.6, [single]13.9, [single]12.6, [single]2.4)
    }
    if ($dots.ContainsKey($state)) {
        $g.CompositingMode = $copy
        $g.FillEllipse((New-Object System.Drawing.SolidBrush $clear), [single]8.9, [single]8.9, [single]7, [single]7)
        $g.CompositingMode = $over
        $dot = [System.Drawing.ColorTranslator]::FromHtml($dots[$state])
        $g.FillEllipse((New-Object System.Drawing.SolidBrush $dot), [single]9.8, [single]9.8, [single]5.2, [single]5.2)
    }
}

# What to draw: @{ Side; State; Ink } for a tray icon, or @{ App = $true } for the program icon.
function Add-Picture($g, [hashtable]$what) {
    if ($what.App) {
        # The white camera on a blue tile, so it shows on any background.
        $tile = [System.Drawing.ColorTranslator]::FromHtml("#0f6cbd")
        $g.FillPath((New-Object System.Drawing.SolidBrush $tile), (New-RoundedRect 0.5 0.5 15 15 3.2))
        $g.TranslateTransform(1.9, 1.6)
        $g.ScaleTransform(0.78, 0.78)
        Add-Glyph $g "host" ([System.Drawing.Color]::White)
    } else {
        Add-Glyph $g $what.Side $what.Ink
        Add-State $g $what.State $what.Ink
    }
}

# Draws on a large canvas whose coordinates are 16 x 16, and returns it reduced to $px pixels.
function New-Image([int]$px, [hashtable]$what) {
    $big = New-Object System.Drawing.Bitmap (($px * $oversample), ($px * $oversample), [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($big)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.ScaleTransform(($px * $oversample / 16.0), ($px * $oversample / 16.0))
    Add-Picture $g $what
    $g.Dispose()

    $small = New-Object System.Drawing.Bitmap ($px, $px, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($small)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
    $edges = New-Object System.Drawing.Imaging.ImageAttributes
    $edges.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)   # no dark fringe at the border
    $g.DrawImage($big, (New-Object System.Drawing.Rectangle 0, 0, $px, $px), 0, 0, $big.Width, $big.Height,
                 [System.Drawing.GraphicsUnit]::Pixel, $edges)
    $g.Dispose(); $big.Dispose()
    $small
}

# One image of an .ico file: a 32-bit bitmap with an (empty) mask, or a PNG for the 256-pixel size.
function Get-IconImageBytes($bitmap) {
    $px = $bitmap.Width
    $stream = New-Object System.IO.MemoryStream
    if ($px -ge 256) {
        $bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
        return ,$stream.ToArray()
    }
    $rect = New-Object System.Drawing.Rectangle 0, 0, $px, $px
    $data = $bitmap.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $pixels = New-Object byte[] ($px * $px * 4)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $pixels, 0, $pixels.Length)
    $bitmap.UnlockBits($data)
    $maskRow = [int][math]::Floor(($px + 31) / 32) * 4

    $w = New-Object System.IO.BinaryWriter $stream
    $w.Write([uint32]40); $w.Write([int32]$px); $w.Write([int32]($px * 2))   # header; the height counts image and mask
    $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]0)
    $w.Write([uint32]($pixels.Length + $maskRow * $px))
    $w.Write([int32]0); $w.Write([int32]0); $w.Write([uint32]0); $w.Write([uint32]0)
    for ($y = $px - 1; $y -ge 0; $y--) { $w.Write($pixels, $y * $px * 4, $px * 4) }   # rows are stored bottom-up
    $w.Write((New-Object byte[] ($maskRow * $px)))
    $w.Flush()
    ,$stream.ToArray()
}

function Save-Icon([string]$name, [int[]]$sizes, [hashtable]$what) {
    $images = foreach ($px in $sizes) {
        $bitmap = New-Image $px $what
        [pscustomobject]@{ Px = $px; Bytes = (Get-IconImageBytes $bitmap) }
        $bitmap.Dispose()
    }
    $path = Join-Path $assets $name
    $file = [System.IO.File]::Create($path)
    $w = New-Object System.IO.BinaryWriter $file
    $w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$images.Count)
    $offset = 6 + 16 * $images.Count
    foreach ($image in $images) {
        $w.Write([byte]($image.Px % 256)); $w.Write([byte]($image.Px % 256))   # 0 stands for 256
        $w.Write([byte]0); $w.Write([byte]0); $w.Write([uint16]1); $w.Write([uint16]32)
        $w.Write([uint32]$image.Bytes.Length); $w.Write([uint32]$offset)
        $offset += $image.Bytes.Length
    }
    foreach ($image in $images) { $w.Write([byte[]]$image.Bytes) }
    $w.Dispose()
    "{0,-28} {1,6:N0} bytes" -f $name, (Get-Item $path).Length
}

foreach ($side in "host", "vm") {
    foreach ($state in "plain", "ready", "live", "paused", "problem") {
        foreach ($theme in $inks.Keys | Sort-Object) {
            $ink = [System.Drawing.ColorTranslator]::FromHtml($inks[$theme])
            Save-Icon "$side-$state-$theme.ico" $traySizes @{ Side = $side; State = $state; Ink = $ink }
        }
    }
}

Save-Icon "app.ico" $appSizes @{ App = $true }
