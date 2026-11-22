param(
    [Parameter(Mandatory)][ValidateSet('OutdoorWater', 'CrystalLake', 'Breath', 'Whispers')][string]$Case,
    [Parameter(Mandatory)][string]$RunPath,
    [Parameter(Mandatory)][string]$ReportPath,
    [string]$ScenarioPath
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$images = [System.Collections.Generic.List[System.Drawing.Bitmap]]::new()

function Open-Capture([string]$Name) {
    $frame = [System.Drawing.Bitmap]::new((Join-Path $RunPath $Name))
    $images.Add($frame)
    if ($frame.Width -ne 1280 -or $frame.Height -ne 900) {
        throw "Expected the 1280x900 viewport declared by the scenario in $Name"
    }
    return $frame
}

function Measure-FrameChange($First, $Second, [int[]]$Region) {
    $total = 0
    $samples = 0
    for ($y = $Region[1]; $y -lt $Region[3]; $y += 2) {
        for ($x = $Region[0]; $x -lt $Region[2]; $x += 2) {
            $a = $First.GetPixel($x, $y)
            $b = $Second.GetPixel($x, $y)
            $total += [Math]::Abs($a.R - $b.R) + [Math]::Abs($a.G - $b.G) + [Math]::Abs($a.B - $b.B)
            $samples++
        }
    }
    return [Math]::Round($total / (3 * $samples), 3)
}

function Measure-TextInk($Frame, [int[]]$Region) {
    $ink = @{ White = 0; Pink = 0; Cyan = 0 }
    for ($y = $Region[1]; $y -lt $Region[3]; $y++) {
        for ($x = $Region[0]; $x -lt $Region[2]; $x++) {
            $p = $Frame.GetPixel($x, $y)
            $lo = [Math]::Min([int]$p.R, [Math]::Min([int]$p.G, [int]$p.B))
            $hi = [Math]::Max([int]$p.R, [Math]::Max([int]$p.G, [int]$p.B))
            if ($lo -gt 175 -and $hi - $lo -lt 42) { $ink.White++ }
            if ($p.R -gt 165 -and $p.B -gt 165 -and $p.R - $p.G -gt 35 -and $p.B - $p.G -gt 35) { $ink.Pink++ }
            if ($p.G -gt 160 -and $p.B -gt 160 -and [Math]::Min([int]$p.G, [int]$p.B) - $p.R -gt 60) { $ink.Cyan++ }
        }
    }
    return $ink
}

try {
    $report = [ordered]@{ version = 1; case = $Case; run = (Split-Path -Leaf $RunPath) }
    switch ($Case) {
        { $_ -in 'OutdoorWater', 'CrystalLake' } {
            $first = Open-Capture '01-water-frame-1.png'
            $middle = Open-Capture '02-water-frame-16.png'
            $repeat = Open-Capture '03-water-frame-1-after-loop.png'
            if (!$ScenarioPath -and $Case -eq 'CrystalLake') {
                $ScenarioPath = Join-Path $PSScriptRoot '74-crystal-lake-water-animation.json'
            }
            $regions = (Get-Content -LiteralPath $ScenarioPath -Raw | ConvertFrom-Json).qaWaterRegions
            foreach ($region in 'surface', 'dryShore') {
                [int[]]$box = $regions.$region
                if ($box.Count -ne 4 -or $box[0] -lt 0 -or $box[1] -lt 0 -or $box[2] -gt $first.Width -or $box[3] -gt $first.Height -or $box[0] -ge $box[2] -or $box[1] -ge $box[3]) {
                    throw "Invalid $region pixel rectangle in $ScenarioPath"
                }
            }
            $water = $regions.surface
            $bank = $regions.dryShore
            $report.regions = $regions
            $report.halfCycle = Measure-FrameChange $first $middle $water
            $report.fullCycle = Measure-FrameChange $first $repeat $water
            $report.dryShore = Measure-FrameChange $first $middle $bank
            $report.passed = $report.halfCycle -gt 1 -and $report.halfCycle -gt 3 * $report.fullCycle -and $report.halfCycle -gt 3 * $report.dryShore
        }
        Breath {
            # The caption sits inside the blue fill. Checking the font string alone misses occlusion.
            $label = @(603, 112, 677, 130)
            $report.draining = (Measure-TextInk (Open-Capture '03-breath-draining.png') $label).White
            $report.refilling = (Measure-TextInk (Open-Capture '04-breath-refilling.png') $label).White
            $report.passed = $report.draining -gt 18 -and $report.refilling -gt 18
        }
        Whispers {
            # Cover only the message rows of the selected stock tab.
            $history = @(40, 627, 455, 767)
            $report.original = Measure-TextInk (Open-Capture '02-whisper-tab-history.png') $history
            $report.recolored = Measure-TextInk (Open-Capture '04-existing-whispers-recolored.png') $history
            $report.passed = $report.original.Pink -gt 30 -and $report.recolored.Pink -gt 30 -and $report.recolored.Cyan -gt $report.original.Cyan + 30
        }
    }
    $report | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $ReportPath -Encoding utf8
    if (!$report.passed) { throw "$Case screenshot check failed. Measurements are in $ReportPath" }
} finally {
    foreach ($frame in $images) { $frame.Dispose() }
}
