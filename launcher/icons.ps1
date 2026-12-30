# Encode the project artwork as PNG-compressed Windows icon groups.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$folder = [IO.Directory]::CreateDirectory("$PSScriptRoot/../build/LauncherIcons")
$sizes = 16,20,24,32,40,48,64,96,128,256
foreach ($file in Get-ChildItem "$PSScriptRoot/../docs/images/wsuap-logo*.png") {
    $source = [Drawing.Bitmap]::FromFile($file.FullName)
    $output = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($output)
    try {
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]$sizes.Count)
        $offset = 6 + 16 * $sizes.Count
        foreach ($size in $sizes) {
            $bitmap = [Drawing.Bitmap]::new($size,$size)
            $graphics = [Drawing.Graphics]::FromImage($bitmap)
            try {
                $graphics.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
                $graphics.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::Half
                $graphics.DrawImage($source,0,0,$size,$size)
                $entry = $output.Position
                $output.Position = $offset
                $bitmap.Save($output,[Drawing.Imaging.ImageFormat]::Png)
                $end = $output.Position
                $output.Position = $entry
                $writer.Write([byte]($size % 256))
                $writer.Write([byte]($size % 256))
                $writer.Write([uint16]0)
                $writer.Write([uint16]1)
                $writer.Write([uint16]32)
                $writer.Write([uint32]($end - $offset))
                $writer.Write([uint32]$offset)
                $offset = $end
            } finally {
                $graphics.Dispose()
                $bitmap.Dispose()
            }
        }
        [IO.File]::WriteAllBytes((Join-Path $folder.FullName ($file.BaseName + '.ico')), $output.ToArray())
    } finally {
        $source.Dispose()
        $writer.Dispose()
    }
}
