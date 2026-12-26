param(
    [Parameter(Mandatory)][string]$Run,
    [string]$Output
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$directory = (Resolve-Path -LiteralPath $Run).ProviderPath
if (!$Output) { $Output = Join-Path $directory 'gamma-pixels.json' }
$scenario = Get-Content -LiteralPath (Join-Path $directory 'steps.json') -Raw | ConvertFrom-Json
$probe = Get-Content -LiteralPath (Join-Path $directory 'probe.json') -Raw | ConvertFrom-Json
if (!$probe.passed -or $probe.completedSteps -ne $scenario.steps.Count) {
    throw 'The Unreal gamma route did not complete successfully.'
}

$labels = @(
    '01-window-neutral',
    '02-window-075',
    '03-window-125',
    '04-fullscreen-125',
    '05-fullscreen-neutral',
    '06-fullscreen-075',
    '07-fullscreen-desktop',
    '08-fullscreen-restored-075',
    '09-window-restored-075'
)
$numbers = [Globalization.CultureInfo]::InvariantCulture

function Read-Midtones([Drawing.Bitmap]$Image, [string]$Centers) {
    $points = $Centers.Split(';')
    if ($points.Count -ne 4) { throw 'Expected four swatch centers.' }
    $tones = for ($index = 0; $index -lt $points.Count; $index++) {
        $parts = $points[$index].Split(',')
        $x = [double]::Parse($parts[0], $numbers)
        $y = [double]::Parse($parts[1], $numbers)
        if ($x -lt .2 -or $x -gt .8 -or $y -lt .2 -or $y -gt .8 -or
            ($x -lt .5) -ne ($index -in 0, 2) -or ($y -lt .5) -ne ($index -lt 2)) {
            throw "Swatch center is outside its expected quadrant at $x,$y."
        }
        $centerX = [int][Math]::Floor($x * $Image.Width)
        $centerY = [int][Math]::Floor($y * $Image.Height)
        $values = for ($dy = -4; $dy -le 4; $dy++) {
            for ($dx = -4; $dx -le 4; $dx++) {
                $pixel = $Image.GetPixel($centerX + $dx, $centerY + $dy)
                $pixel.R
                $pixel.G
                $pixel.B
            }
        }
        $ordered = @($values | Sort-Object)
        $median = $ordered[121]
        if ([Math]::Abs($ordered[12] - $median) -gt 2 -or [Math]::Abs($ordered[230] - $median) -gt 2) {
            throw "The middle of the swatch at $centerX,$centerY is not a uniform gray patch."
        }
        $median
    }
    for ($index = 1; $index -lt $tones.Count; $index++) {
        if ($tones[$index] - $tones[$index - 1] -lt 10) { throw 'The four gray swatches were not distinct.' }
    }
    $tones
}

$rows = [ordered]@{}
$native = $null
$panelPassed = $false
$restored = $false
foreach ($line in Get-Content -LiteralPath (Join-Path $directory 'client.log')) {
    if ($line -match 'After: Viewport=(?<viewport>\S+), Num=\d+, Size=\((?<width>\d+),(?<height>\d+)\).*?Fullscreen=(?<fullscreen>[01])') {
        $native = [pscustomobject]@{
            Viewport = $Matches.viewport
            Width = [int]$Matches.width
            Height = [int]$Matches.height
            Fullscreen = [int]$Matches.fullscreen
        }
        continue
    }
    if ($line.Contains('QA GAMMA stock Resolution panel forced desktop gamma on in a window')) {
        $panelPassed = $true
    }
    if ($line.Contains('QA GAMMA settings restored')) { $restored = $true }
    if ($line -notmatch 'QA GAMMA (?<label>\d\d-[\w-]+) gamma=(?<gamma>[-\d.]+) slider=(?<slider>[-\d.]+) window=(?<window>[01]) desktop=(?<desktop>[01]) resolution=(?<resolution>\d+x\d+) centers=(?<centers>[\d.,;]+)') {
        continue
    }
    $label = $Matches.label
    if ($label -cnotin $labels -or $rows.Contains($label)) { throw "Unexpected or repeated gamma sample $label." }
    if ($Matches.resolution -cne '1280x720') { throw "Unexpected selected resolution at $label." }
    $path = Join-Path $directory "$label.png"
    $image = [Drawing.Bitmap]::new($path)
    try {
        if ($image.Width -ne 1280 -or $image.Height -ne 720) { throw "Unexpected framebuffer size at $label." }
        $tones = @(Read-Midtones $image $Matches.centers)
        $rows[$label] = [pscustomobject]@{
            Label = $label
            Gamma = [double]::Parse($Matches.gamma, $numbers)
            Slider = [double]::Parse($Matches.slider, $numbers)
            Windowed = [int]$Matches.window -eq 1
            DesktopGamma = [int]$Matches.desktop -eq 1
            NativeSwapchain = $native
            Midtones = $tones
            Screenshot = "$label.png"
            ScreenshotSha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        }
    } finally { $image.Dispose() }
}
if (!$panelPassed -or !$restored) { throw 'Missing the Resolution panel or settings restoration result.' }
if (($rows.Keys -join ',') -cne ($labels -join ',')) { throw 'Missing or out-of-order gamma captures.' }
foreach ($row in $rows.Values) {
    if ($row.Label -like '*fullscreen*' -or $row.Label -ceq '09-window-restored-075') {
        if (!$row.NativeSwapchain -or $row.NativeSwapchain.Fullscreen -ne [int](!$row.Windowed) -or
            $row.NativeSwapchain.Width -ne 1280 -or $row.NativeSwapchain.Height -ne 720) {
            throw "No matching D3D12 swapchain mode was reported for $($row.Label)."
        }
    }
}

function Assert-Midtones([string]$Sample, [string]$Reference, [int]$Direction = 0) {
    for ($index = 0; $index -lt 4; $index++) {
        $delta = $rows[$Sample].Midtones[$index] - $rows[$Reference].Midtones[$index]
        if (($Direction -eq 0 -and [Math]::Abs($delta) -gt 2) -or
            ($Direction -ne 0 -and $Direction * $delta -lt 4)) {
            throw "Swatch $($index + 1) has an unexpected difference of $delta at $Sample vs $Reference."
        }
    }
}

Assert-Midtones '02-window-075' '01-window-neutral'
Assert-Midtones '03-window-125' '01-window-neutral'
Assert-Midtones '04-fullscreen-125' '05-fullscreen-neutral' -1
Assert-Midtones '06-fullscreen-075' '05-fullscreen-neutral' 1
Assert-Midtones '07-fullscreen-desktop' '05-fullscreen-neutral'
Assert-Midtones '08-fullscreen-restored-075' '06-fullscreen-075'
Assert-Midtones '09-window-restored-075' '01-window-neutral'

[ordered]@{
    Passed = $true
    Resolution = '1280x720'
    SettingsRestored = $restored
    WindowedResolutionPanel = $panelPassed
    MaximumNeutralDifference = 2
    MinimumActiveDifference = 4
    Samples = @($rows.Values)
} | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $Output -Encoding UTF8
Get-Item -LiteralPath $Output
