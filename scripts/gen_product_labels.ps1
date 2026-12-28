# gen_product_labels.ps1 — Vitrin sahnesindeki ürünlerin baskı ve etiket görselleri (assets\textures\).
#   powershell -ExecutionPolicy Bypass -File scripts\gen_product_labels.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Add-Type -AssemblyName System.Drawing
$fonts = New-Object Drawing.Text.PrivateFontCollection
$fonts.AddFontFile((Join-Path $root 'assets\fonts\Inter-Regular.ttf'))
$fonts.AddFontFile((Join-Path $root 'assets\fonts\Inter-SemiBold.ttf'))
$regular = $fonts.Families | Where-Object { $_.Name -eq 'Inter' } | Select-Object -First 1
$semi = $fonts.Families | Where-Object { $_.Name -like '*Semi*' } | Select-Object -First 1
if (-not $semi) { $semi = $regular }

function Write-Spaced($g, [string]$text, $family, [double]$px, $brush, [double]$cx, [double]$y, [double]$track) {
    # Harf aralıklı, ortalanmış satır.
    $font = New-Object Drawing.Font $family, ([float]$px), ([Drawing.FontStyle]::Regular), ([Drawing.GraphicsUnit]::Pixel)
    $fmt = [Drawing.StringFormat]::GenericTypographic.Clone()
    $fmt.FormatFlags = $fmt.FormatFlags -bor [Drawing.StringFormatFlags]::MeasureTrailingSpaces
    $w = @(); foreach ($c in $text.ToCharArray()) { $w += $g.MeasureString([string]$c, $font, 10000, $fmt).Width }
    $total = ($w | Measure-Object -Sum).Sum + $track * ($text.Length - 1)
    $x = $cx - $total / 2
    for ($i = 0; $i -lt $text.Length; $i++) {
        $g.DrawString([string]$text[$i], $font, $brush, [float]$x, [float]$y, $fmt)
        $x += $w[$i] + $track
    }
    $font.Dispose()
}
function New-Canvas([int]$w, [int]$h, $back) {
    $b = New-Object Drawing.Bitmap $w, $h, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [Drawing.Graphics]::FromImage($b)
    $g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAliasGridFit'; $g.PixelOffsetMode = 'HighQuality'
    $g.Clear($back)
    return $b, $g
}
$out = Join-Path $root 'assets\textures'

# Parfüm: cama baskı. Beyaz = mürekkep (opaklık maskesi olarak kullanılır).
$b, $g = New-Canvas 1216 832 ([Drawing.Color]::Black)
$white = [Drawing.Brushes]::White
Write-Spaced $g 'PHOTON' $semi 176 $white 608 230 34
$g.FillRectangle($white, 548, 476, 120, 5)
Write-Spaced $g 'eau de lumi&#232;re'.Replace('&#232;', [string][char]0xE8) $regular 72 $white 608 520 6
Write-Spaced $g '50 ml' $regular 50 $white 608 668 8
$b.Save((Join-Path $out 'label_perfume_mask.png')); $g.Dispose(); $b.Dispose()

# Serum: şişeyi saran krem kâğıt (çevre 107 mm, yükseklik 32 mm). Ön yüz u = 0,75.
$b, $g = New-Canvas 2140 640 ([Drawing.Color]::FromArgb(244, 236, 224))
$ink = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(58, 42, 34))
$accent = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(214, 96, 48))
$cx = 2140 * 0.75
Write-Spaced $g 'PHOTON' $semi 96 $ink $cx 130 18
$g.FillEllipse($accent, [float]($cx - 13), 282, 26, 26)
Write-Spaced $g 'vitamin c serum' $regular 50 $ink $cx 350 3
Write-Spaced $g '30 ml' $regular 40 $ink $cx 470 5
$b.Save((Join-Path $out 'label_serum.png')); $g.Dispose(); $b.Dispose()
Get-ChildItem $out -Filter 'label_*' | Select-Object Name, Length
