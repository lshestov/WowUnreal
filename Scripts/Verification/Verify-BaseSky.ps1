# Requires PowerShell 7 on Windows. Supply the four fixed-phase reference
# capture directories followed by the three captures of the candidate.
param(
    [Parameter(Mandatory)] [string]$OldOff,
    [Parameter(Mandatory)] [string]$OldOnly10,
    [Parameter(Mandatory)] [string]$OldMixed,
    [Parameter(Mandatory)] [string]$OldContinuous,
    [Parameter(Mandatory)] [string]$Only10,
    [Parameter(Mandatory)] [string]$Mixed,
    [Parameter(Mandatory)] [string]$Continuous
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$view = 'eye=V(X=171666.59, Y=-266666.59, Z=30000.00) rotation=R(P=35.00, Y=18.99) fov=71.8586 base=1 poseMs=0 effect=0 light=0 layers='
$mixedLayers = '10:0.198665,7:0.808653'

function Read-Witness($Png) {
    $image = [System.Drawing.Bitmap]::new((Resolve-Path -LiteralPath $Png).Path)
    try {
        if ($image.Width -ne 1280 -or $image.Height -ne 900) {
            throw "Unexpected viewport in $Png"
        }
        for ($y=86; $y -lt 95; $y++) {
            for ($x=466; $x -lt 475; $x++) {
                $image.GetPixel($x, $y)
            }
        }
    } finally {
        $image.Dispose()
    }
}

function Read-Run($Folder, $Mode) {
    $resolved = (Resolve-Path -LiteralPath $Folder).Path
    $report = Get-Content -Raw -LiteralPath (Join-Path $resolved 'runtime.json') | ConvertFrom-Json
    $step = @($report.steps | Where-Object name -eq 'void-overlap')
    if (!$report.passed -or $report.networkLogin -or $step.Count -ne 1 -or $step[0].indoors -or $step[0].area -ne 3483) {
        throw "Unexpected performance route in $resolved"
    }
    $log = Get-Content -Raw -LiteralPath (Join-Path $resolved 'client.log')
    if ($log -notmatch 'Log file closed' -or $log -match 'Fatal error:|Assertion failed:|Failed to compile Material|invalid ShaderMap|will use default material') {
        throw "Incomplete client log or fatal/rendering errors in $resolved"
    }
    $command = [regex]::Match($log, '(?m)^LogInit: Command Line: ([^\r\n]+)').Groups[1].Value
    foreach ($required in @('-d3d12', '-NoSound', 'r.HDR.EnableHDROutput 0', 'r.AntiAliasingMethod 0',
            'r.ScreenPercentage 100', 'r.DynamicRes.OperationMode 0', 'r.BloomQuality 0')) {
        if (!$command.Contains($required, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Missing $required in $resolved"
        }
    }
    $sample = [regex]::Matches($log, 'WorldPerformance sample phase=void-overlap engineFrame=(?<frame>\d+)')
    if ($sample.Count -ne 1) { throw "Expected one settled void-overlap sample in $resolved" }
    $frame = [int64]$sample[0].Groups['frame'].Value
    $events = @([regex]::Matches($log, 'SKYM2_PROBE frame=(?<frame>\d+) ticket=(?<ticket>\d+) map=(?<map>-?\d+) state=(?<state>\S+)[ \t]*(?<view>[^\r\n]*)') |
        ForEach-Object {
            [pscustomobject]@{
                frame = [int64]$_.Groups['frame'].Value
                ticket = [int64]$_.Groups['ticket'].Value
                map = [int]$_.Groups['map'].Value
                state = $_.Groups['state'].Value
                view = $_.Groups['view'].Value.Trim()
            }
        } | Where-Object frame -le $frame)
    $display = $events | Select-Object -Last 1
    if ($Mode -eq 'off') {
        if ($events.Count) { throw "Unexpected sky probe in control $resolved" }
    } else {
        $expectedState = if ($Mode -eq 'continuous') {'continuous-submitted'} else {'sampled-and-switched'}
        $expectedView = if ($Mode -eq 'only-10') {$view + '10:0.198665'} else {$view + $mixedLayers}
        if (!$display -or $display.state -ne $expectedState -or $display.map -ne 530 -or $display.view -ne $expectedView) {
            throw "Last sky event before the void-overlap sample has a different mode or POV in $resolved"
        }
        if ($Mode -eq 'continuous') {
            if ($frame - $display.frame -gt 300) { throw "Stale continuous submission in $resolved" }
        } else {
            $ready = @($events | Where-Object {
                $_.ticket -eq ($display.ticket - 1) -and $_.view -eq $expectedView -and $_.frame -le $display.frame -and
                $_.state -in @('enqueued-models-only', 'models-only-sampled')
            })
            $final = @($events | Where-Object {
                $_.ticket -eq $display.ticket -and $_.state -eq 'enqueued' -and $_.view -eq $expectedView -and $_.frame -lt $display.frame
            })
            if ($ready.Count -ne 2 -or $ready[0].state -ne 'enqueued-models-only' -or
                $ready[1].state -ne 'models-only-sampled' -or $final.Count -ne 1) {
                throw "Incomplete static sky ticket sequence in $resolved"
            }
        }
    }
    $pixels = @(Read-Witness (Join-Path $resolved 'void-overlap.png'))
    $means = foreach ($channel in @('R','G','B')) {
        ($pixels | Measure-Object -Property $channel -Average).Average
    }
    [pscustomobject]@{
        folder = $resolved
        sampleFrame = $frame
        display = $display
        position = $step[0].position
        fog = @($step[0].fogStartYards, $step[0].fogEndYards, $step[0].fogExponent)
        pixels = $pixels
        meanRgb = @($means)
        centerRgb = @($pixels[40].R, $pixels[40].G, $pixels[40].B)
    }
}

function Compare-Witness($Left, $Right) {
    $errors = for ($index=0; $index -lt $Left.pixels.Count; $index++) {
        $a = $Left.pixels[$index]
        $b = $Right.pixels[$index]
        [Math]::Max([Math]::Abs($a.R - $b.R), [Math]::Max([Math]::Abs($a.G - $b.G), [Math]::Abs($a.B - $b.B)))
    }
    $stats = $errors | Measure-Object -Average -Maximum
    [ordered]@{meanMaxChannel = $stats.Average; maxChannel = $stats.Maximum}
}

$runs = [ordered]@{
    oldOff = Read-Run $OldOff 'off'
    oldOnly10 = Read-Run $OldOnly10 'only-10'
    oldMixed = Read-Run $OldMixed 'mixed'
    oldContinuous = Read-Run $OldContinuous 'continuous'
}
$checks = [ordered]@{}
$comparison = [ordered]@{oldMixedVsOldContinuous = Compare-Witness $runs.oldMixed $runs.oldContinuous}
$runs.newOnly10 = Read-Run $Only10 'only-10'
$runs.newMixed = Read-Run $Mixed 'mixed'
$runs.newContinuous = Read-Run $Continuous 'continuous'
foreach ($run in $runs.Values) {
    if ($run.position -ne $runs.oldOff.position -or (($run.fog -join '|') -ne ($runs.oldOff.fog -join '|'))) {
        throw "Position or fog differs from the original capture in $($run.folder)"
    }
}
$comparison.only10MeanChannelIncrease = @(for ($n=0; $n -lt 3; $n++) {
    $runs.newOnly10.meanRgb[$n] - $runs.oldOnly10.meanRgb[$n]
})
$comparison.newMixedVsNewContinuous = Compare-Witness $runs.newMixed $runs.newContinuous
$comparison.newVsOldContinuous = Compare-Witness $runs.newContinuous $runs.oldContinuous
$checks.only10Brightened = ($comparison.only10MeanChannelIncrease | Measure-Object -Minimum).Minimum -ge 60
$checks.mixedMatchesContinuous = $comparison.newMixedVsNewContinuous.meanMaxChannel -le 4 -and
    $comparison.newMixedVsNewContinuous.maxChannel -le 7
$checks.continuousStable = $comparison.newVsOldContinuous.meanMaxChannel -le 3 -and
    $comparison.newVsOldContinuous.maxChannel -le 5

$summaries = [ordered]@{}
foreach ($key in $runs.Keys) {
    $summaries[$key] = $runs[$key] | Select-Object folder, sampleFrame, display, meanRgb, centerRgb
}
$passed = $false -notin $checks.Values
[ordered]@{passed=$passed; crop=[ordered]@{x=466; y=86; width=9; height=9};
    checks=$checks; comparison=$comparison; runs=$summaries} | ConvertTo-Json -Depth 7
if (!$passed) { throw 'One or more sky PNG criteria failed' }
