param(
    [Parameter(Mandatory)][string]$Frame,
    [Parameter(Mandatory)][string]$NoFog,
    [switch]$AssertAligned
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function Measure-Region([System.Drawing.Rectangle]$Rect) {
    $r = $g = $b = $largeRed = 0
    for ($y = $Rect.Top; $y -lt $Rect.Bottom; $y++) {
        for ($x = $Rect.Left; $x -lt $Rect.Right; $x++) {
            $a = $candidate.GetPixel($x,$y)
            $z = $baseline.GetPixel($x,$y)
            $dr = $a.R - $z.R
            $r += $dr
            $g += $a.G - $z.G
            $b += $a.B - $z.B
            if ($dr -gt 20) { $largeRed++ }
        }
    }
    $area = $Rect.Width * $Rect.Height
    return [ordered]@{ red = $r/$area; green = $g/$area; blue = $b/$area; redOver20Fraction = $largeRed/$area }
}

function Find-FogStart([int]$Row) {
    $count = 0
    for ($x = 320; $x -lt 820; $x++) {
        if (($candidate.GetPixel($x,$Row).R - $baseline.GetPixel($x,$Row).R) -gt 20) {
            $count++
            if ($count -eq 6) { return $x - 5 }
        } else { $count = 0 }
    }
    return $null
}

$candidate = [System.Drawing.Bitmap]::new((Resolve-Path -LiteralPath $Frame).Path)
$baseline = [System.Drawing.Bitmap]::new((Resolve-Path -LiteralPath $NoFog).Path)
try {
    if ($candidate.Width -ne 1280 -or $candidate.Height -ne 900 -or $baseline.Size -ne $candidate.Size) {
        throw 'Expected two unscaled 1280x900 side-wall-air captures.'
    }
    $geometry = $null
    $maxGradient = 0
    for ($x = 825; $x -lt 868; $x++) {
        $gradient = [math]::Abs($baseline.GetPixel($x,385).G - $baseline.GetPixel($x-1,385).G)
        if ($gradient -gt $maxGradient) { $geometry = $x; $maxGradient = $gradient }
    }
    $default = Measure-Region ([Drawing.Rectangle]::new(775,337,32,55))
    $half = Measure-Region ([Drawing.Rectangle]::new(425,182,30,30))
    $background = Measure-Region ([Drawing.Rectangle]::new(895,220,90,35))
    $good = $maxGradient -gt 20 -and [math]::Abs($geometry - 843) -le 3 -and
        $default.redOver20Fraction -le .01 -and $half.redOver20Fraction -le .01 -and $background.red -gt 8
    [ordered]@{ frame = $Frame; noFog = $NoFog; alignedAndFogActive = $good;
        geometryEdgeAt385 = $geometry; fogStartAt385 = (Find-FogStart 385); fogStartAt193 = (Find-FogStart 193);
        defaultWall = $default; halfWall = $half; distantFog = $background } | ConvertTo-Json -Depth 5
} finally {
    $candidate.Dispose()
    $baseline.Dispose()
}
if ($AssertAligned) {
    if ($good) { exit 0 }
    exit 1
}
