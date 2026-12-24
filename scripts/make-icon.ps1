# Generates assets/branding/LumenWall.ico from the official branding PNGs.
# Uses only Windows PowerShell / .NET (System.Drawing); no third-party tools.
param(
    [string]$BrandingDir = (Join-Path (Split-Path -Parent $PSScriptRoot) 'assets\branding'),
    [string]$OutputPath = ''
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $OutputPath = Join-Path $BrandingDir 'LumenWall.ico'
}

function Get-AlphaBounds {
    param([System.Drawing.Bitmap]$Bitmap)

    $rect = New-Object System.Drawing.Rectangle(0, 0, $Bitmap.Width, $Bitmap.Height)
    $data = $Bitmap.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        $bytes = New-Object byte[] ($data.Stride * $data.Height)
        [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)

        $minX = $Bitmap.Width
        $minY = $Bitmap.Height
        $maxX = -1
        $maxY = -1
        for ($y = 0; $y -lt $Bitmap.Height; $y++) {
            $row = $y * $data.Stride
            for ($x = 0; $x -lt $Bitmap.Width; $x++) {
                if ($bytes[$row + $x * 4 + 3] -ge 8) {
                    if ($x -lt $minX) { $minX = $x }
                    if ($x -gt $maxX) { $maxX = $x }
                    if ($y -lt $minY) { $minY = $y }
                    if ($y -gt $maxY) { $maxY = $y }
                }
            }
        }
        if ($maxX -lt $minX -or $maxY -lt $minY) {
            throw "The image '$($Bitmap.Width)x$($Bitmap.Height)' contains no visible pixels."
        }
        return New-Object System.Drawing.Rectangle($minX, $minY, ($maxX - $minX + 1), ($maxY - $minY + 1))
    }
    finally {
        $Bitmap.UnlockBits($data)
    }
}

function New-IconFrame {
    param(
        [System.Drawing.Bitmap]$Source,
        [System.Drawing.Rectangle]$ContentBounds,
        [int]$Size
    )

    $canvas = New-Object System.Drawing.Bitmap($Size, $Size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($canvas)
    try {
        $graphics.Clear([System.Drawing.Color]::Transparent)
        $graphics.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceOver
        $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
        $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality

        # Keep a small transparent margin so the glyph never touches the icon edges.
        $padding = [Math]::Max(1.0, $Size * 0.035)
        $inner = [Math]::Max(1.0, $Size - 2.0 * $padding)
        $scale = [Math]::Min($inner / $ContentBounds.Width, $inner / $ContentBounds.Height)
        $drawWidth = $ContentBounds.Width * $scale
        $drawHeight = $ContentBounds.Height * $scale
        $drawX = ($Size - $drawWidth) / 2.0
        $drawY = ($Size - $drawHeight) / 2.0

        $destRect = New-Object System.Drawing.Rectangle(
            [int][Math]::Floor($drawX), [int][Math]::Floor($drawY),
            [int][Math]::Ceiling($drawWidth), [int][Math]::Ceiling($drawHeight))
        $srcRect = New-Object System.Drawing.Rectangle(
            $ContentBounds.X, $ContentBounds.Y, $ContentBounds.Width, $ContentBounds.Height)
        $graphics.DrawImage($Source, $destRect, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)
    }
    finally {
        $graphics.Dispose()
    }
    return $canvas
}

function Get-PngBytes {
    param([System.Drawing.Bitmap]$Bitmap)

    $stream = New-Object System.IO.MemoryStream
    try {
        $Bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
        return $stream.ToArray()
    }
    finally {
        $stream.Dispose()
    }
}

function Get-DibBytes {
    param([System.Drawing.Bitmap]$Bitmap)

    $width = $Bitmap.Width
    $height = $Bitmap.Height
    $rect = New-Object System.Drawing.Rectangle(0, 0, $width, $height)
    $data = $Bitmap.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        $pixels = New-Object byte[] ($data.Stride * $height)
        [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $pixels, 0, $pixels.Length)

        $pixelBytes = $width * $height * 4
        $maskStride = [int](([Math]::Floor(($width + 31) / 32)) * 4)
        $maskBytes = $maskStride * $height
        $stream = New-Object System.IO.MemoryStream
        $writer = New-Object System.IO.BinaryWriter($stream)
        try {
            # BITMAPINFOHEADER: height is doubled to account for the 1-bit AND mask.
            $writer.Write([uint32]40)
            $writer.Write([int32]$width)
            $writer.Write([int32]($height * 2))
            $writer.Write([uint16]1)
            $writer.Write([uint16]32)
            $writer.Write([uint32]0) # BI_RGB
            $writer.Write([uint32]($pixelBytes + $maskBytes))
            $writer.Write([int32]0)
            $writer.Write([int32]0)
            $writer.Write([uint32]0)
            $writer.Write([uint32]0)

            # XOR bitmap, bottom-up BGRA.
            for ($y = $height - 1; $y -ge 0; $y--) {
                $rowStart = $y * $data.Stride
                $writer.Write($pixels, $rowStart, $width * 4)
            }

            # AND mask, bottom-up, 1 bit per pixel (1 = transparent).
            $maskRow = New-Object byte[] $maskStride
            for ($y = $height - 1; $y -ge 0; $y--) {
                [Array]::Clear($maskRow, 0, $maskRow.Length)
                $rowStart = $y * $data.Stride
                for ($x = 0; $x -lt $width; $x++) {
                    if ($pixels[$rowStart + $x * 4 + 3] -lt 128) {
                        $maskIndex = [int][Math]::Floor($x / 8)
                        $maskRow[$maskIndex] = $maskRow[$maskIndex] -bor (0x80 -shr ($x -band 7))
                    }
                }
                $writer.Write($maskRow, 0, $maskStride)
            }
            $writer.Flush()
            return $stream.ToArray()
        }
        finally {
            $writer.Dispose()
            $stream.Dispose()
        }
    }
    finally {
        $Bitmap.UnlockBits($data)
    }
}

$sizes = @(
    @{ File = 'lumenwall-icon.png'; Size = 256; Png = $true },
    @{ File = 'lumenwall-icon.png'; Size = 48; Png = $false },
    @{ File = 'lumenwall-icon.png'; Size = 32; Png = $false },
    @{ File = 'lumenwall-icon-simple.png'; Size = 24; Png = $false },
    @{ File = 'lumenwall-icon-simple.png'; Size = 16; Png = $false }
)

$sources = @{}
foreach ($entry in $sizes) {
    $key = $entry.File
    if (-not $sources.ContainsKey($key)) {
        $path = Join-Path $BrandingDir $key
        if (-not (Test-Path -LiteralPath $path)) {
            throw "Missing branding asset: $path"
        }
        $bitmap = New-Object System.Drawing.Bitmap($path)
        $sources[$key] = @{
            Bitmap = $bitmap
            Bounds = Get-AlphaBounds -Bitmap $bitmap
        }
    }
}

$frames = New-Object System.Collections.Generic.List[object]
try {
    foreach ($entry in $sizes) {
        $source = $sources[$entry.File]
        $frameBitmap = New-IconFrame -Source $source.Bitmap -ContentBounds $source.Bounds -Size $entry.Size
        try {
            if ($entry.Png) {
                $bytes = Get-PngBytes -Bitmap $frameBitmap
            } else {
                $bytes = Get-DibBytes -Bitmap $frameBitmap
            }
            $frames.Add(@{ Size = $entry.Size; Bytes = $bytes })
        }
        finally {
            $frameBitmap.Dispose()
        }
    }
}
finally {
    foreach ($source in $sources.Values) {
        $source.Bitmap.Dispose()
    }
}

$outDir = Split-Path -Parent $OutputPath
if (-not [string]::IsNullOrWhiteSpace($outDir)) {
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
}

$stream = New-Object System.IO.MemoryStream
$writer = New-Object System.IO.BinaryWriter($stream)
try {
    $writer.Write([uint16]0) # reserved
    $writer.Write([uint16]1) # icon type
    $writer.Write([uint16]$frames.Count)

    $offset = 6 + 16 * $frames.Count
    foreach ($frame in $frames) {
        $dimension = if ($frame.Size -ge 256) { 0 } else { $frame.Size }
        $writer.Write([byte]$dimension)
        $writer.Write([byte]$dimension)
        $writer.Write([byte]0) # palette count
        $writer.Write([byte]0) # reserved
        $writer.Write([uint16]1) # color planes
        $writer.Write([uint16]32) # bits per pixel
        $writer.Write([uint32]$frame.Bytes.Length)
        $writer.Write([uint32]$offset)
        $offset += $frame.Bytes.Length
    }
    foreach ($frame in $frames) {
        $writer.Write($frame.Bytes, 0, $frame.Bytes.Length)
    }
    $writer.Flush()
    [System.IO.File]::WriteAllBytes($OutputPath, $stream.ToArray())
}
finally {
    $writer.Dispose()
    $stream.Dispose()
}

Write-Host ("Created {0} with sizes: {1}" -f $OutputPath, (($sizes | ForEach-Object { $_.Size }) -join ', '))
