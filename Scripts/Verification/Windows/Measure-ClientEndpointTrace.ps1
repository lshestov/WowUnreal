#Requires -Version 7.0
# Analyze a saved process-only trace. This script never opens a Windows audio device.
param(
    [Parameter(Mandatory)][string]$AnalyzeDirectory,
    [ValidateSet('Control','Swap')][string]$Mode,
    [switch]$EndpointMeters
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Read-PhaseResults {
    param([string]$Directory, [string]$Scenario)

    $capture = Get-Content -Raw -LiteralPath (Join-Path $Directory 'output-gaps.json') | ConvertFrom-Json
    if ('clockSchema' -notin $capture.PSObject.Properties.Name -or $capture.clockSchema -ne 2) {
        throw "Legacy trace has only the first packet timestamp. Phase coverage cannot be recovered from $Directory"
    }
    $timeline = @(Get-Content -LiteralPath (Join-Path $Directory 'probe-timeline.jsonl') | ConvertFrom-Json)
    if (!$timeline.Count -or !$capture.clientProbe -or $capture.toneExit -ne 0 -or $capture.discontinuities -ne 0 -or
        $capture.timestampErrors -ne 0 -or $capture.missingFrames -ne 0 -or $capture.clockErrors -ne 0 -or
        $capture.qpcFrequency -le 0 -or $capture.packets -ne $capture.packetClock.Count -or $timeline[-1].event -ne 'passed') {
        throw "The $Scenario client or digital output trace was incomplete. See $Directory"
    }

    $phases = if ($Scenario -eq 'control') {
        [ordered]@{ continuous = 'A' }
    } else {
        [ordered]@{
            baseline = 'A'; 'explicit-default-changed' = 'A'; 'explicit-removed' = 'B'; 'explicit-returned' = 'A'
            'follow-default' = 'A'; 'default-changed' = 'B'; 'default-restored' = 'A'
        }
    }
    [long]$captureStart = $capture.captureStartQpc100ns
    [long]$captureEnd = $capture.captureEndQpc100ns
    if ($captureStart -le 0 -or $captureEnd -le $captureStart -or
        [long]$timeline[0].qpc100ns -lt $captureStart -or [long]$timeline[-1].qpc100ns -gt $captureEnd) {
        throw 'Client events are outside the WASAPI observer clock interval.'
    }
    [long]$previousQpc = 0
    foreach ($event in $timeline) {
        if ([long]$event.qpc100ns -lt $previousQpc) { throw 'Client QPC timeline went backwards.' }
        $previousQpc = [long]$event.qpc100ns
    }
    [long]$lastPacket = 0
    [long]$previousRead = $captureStart
    [long]$clockedFrames = 0
    foreach ($packet in $capture.packetClock) {
        if ([long]$packet.qpc100ns -le $lastPacket -or [long]$packet.readQpc100ns -lt $previousRead -or
            [long]$packet.readQpc100ns -gt $captureEnd -or [long]$packet.qpc100ns -gt ([long]$packet.readQpc100ns + 100000) -or
            $packet.frames -le 0) {
            throw 'The process loopback packet clock is inconsistent with observer QPC.'
        }
        $lastPacket = [long]$packet.qpc100ns
        $previousRead = [long]$packet.readQpc100ns
        $clockedFrames += [long]$packet.frames
    }
    if ($clockedFrames -ne $capture.capturedFrames -or !$capture.clockSpans.Count) {
        throw 'The process loopback capture has no complete packet timeline.'
    }
    $edges = [Collections.Generic.List[object]]::new()
    [long]$lastEnd = [long]$capture.clockSpans[0].startQpc100ns
    if ($lastEnd -ne [long]$capture.packetClock[0].qpc100ns) { throw 'The first span does not match the first packet.' }
    if ($captureStart -lt $lastEnd) {
        $edges.Add([pscustomobject]@{kind='no-packets'; startQpc100ns=$captureStart; endQpc100ns=$lastEnd})
    }
    foreach ($span in $capture.clockSpans) {
        if ($span.kind -notin @('tone', 'silent-pcm', 'clock-seam', 'no-packets') -or
            [long]$span.startQpc100ns -ne $lastEnd -or [long]$span.endQpc100ns -le $lastEnd) {
            throw 'The digital QPC spans overlap or omit an interval.'
        }
        $edges.Add($span)
        $lastEnd = [long]$span.endQpc100ns
    }
    if ($lastEnd -ne [long]$capture.lastPacketEndQpc100ns -or $lastEnd -gt ($captureEnd + 200000)) {
        throw 'The last digital span is outside the capture clock.'
    }
    if ($lastEnd -lt $captureEnd) {
        $edges.Add([pscustomobject]@{kind='no-packets'; startQpc100ns=$lastEnd; endQpc100ns=$captureEnd})
    }
    $tone = @($edges | Where-Object kind -eq 'tone')
    if (!$tone.Count) { throw "The $Scenario run did not emit the test tone" }
    $silences = @($edges | Where-Object { $_.kind -in @('no-packets','silent-pcm') -and
        [long]$_.startQpc100ns -gt [long]$tone[0].startQpc100ns -and [long]$_.endQpc100ns -lt [long]$tone[-1].endQpc100ns })
    if ($Scenario -eq 'control' -and $silences.Count) { throw 'The continuous digital-output control contains an internal gap' }
    if (@($timeline | Where-Object event -eq 'settled').Count -ne $phases.Count) { throw "Wrong number of completed $Scenario phases" }

    $meterPath = Join-Path $Directory 'endpoints.jsonl'
    $meterClockDriftMs = $null
    $meter = @()
    if ($EndpointMeters) {
        $meter = @(Get-Content -LiteralPath $meterPath | ConvertFrom-Json)
        if ($meter.Count -lt 2) { throw 'The endpoint meter clock has fewer than two observations.' }
        [long]$lastMeterTime = 0
        foreach ($sample in $meter) {
            if ([long]$sample.qpc100ns -le $lastMeterTime) { throw 'Endpoint meter QPC went backwards.' }
            $lastMeterTime = [long]$sample.qpc100ns
        }
        $meterClockDriftMs = (([long]$meter[-1].qpc100ns - [long]$meter[0].qpc100ns) / 10000.0) -
            ([double]$meter[-1].elapsedMs - [double]$meter[0].elapsedMs)
        if ([Math]::Abs($meterClockDriftMs) -gt 1.0) { throw 'Endpoint meter elapsed time does not match its QPC interval.' }
    }
    $knownMeters = @{}
    $previous = ''
    [long]$previousEnd = $captureStart
    $results = foreach ($phase in $phases.Keys) {
        $begin = @($timeline | Where-Object { $_.phase -eq $phase -and $_.event -eq 'begin' })
        $observed = @($timeline | Where-Object { $_.phase -eq $phase -and $_.event -eq 'observed' })
        $settled = @($timeline | Where-Object { $_.phase -eq $phase -and $_.event -eq 'settled' })
        $expected = $phases[$phase]
        if ($begin.Count -ne 1 -or $observed.Count -lt 1 -or $settled.Count -ne 1 -or
            $settled[0].actual -ne $expected -or $settled[0].wave -ne $timeline[0].wave -or
            !$settled[0].wave -or $settled[0].pcmBytes -le $observed[-1].pcmBytes) {
            throw "Unexpected XAudio2 output or PCM cursor at $phase"
        }
        if ($previous -and $begin[0].actual -ne $previous) { throw "Unobserved transition before $phase" }

        [long]$start = $begin[0].qpc100ns
        [long]$end = $settled[0].qpc100ns
        [long]$settledStart = [Math]::Max($start, $end - 3500000L)
        if ($start -lt $previousEnd -or $end -le $start -or [long]$observed[0].qpc100ns -lt $start -or
            [long]$observed[-1].qpc100ns -ge $end) { throw "Invalid event order at $phase" }
        [long]$tone100ns = 0
        [long]$settledTone100ns = 0
        [long]$unknown100ns = 0
        [long]$clockSeams100ns = 0
        $phaseGaps = @(foreach ($span in $edges) {
            [long]$inStart = [Math]::Max($start, [long]$span.startQpc100ns)
            [long]$inEnd = [Math]::Min($end, [long]$span.endQpc100ns)
            if ($inEnd -le $inStart) { continue }
            $duration = $inEnd - $inStart
            if ($span.kind -eq 'tone') {
                $tone100ns += $duration
                $settledTone100ns += [Math]::Max(0L, $inEnd - [Math]::Max($inStart, $settledStart))
            } elseif ($span.kind -eq 'clock-seam') {
                $clockSeams100ns += $duration
            } else {
                if ($span.kind -eq 'no-packets') { $unknown100ns += $duration }
                [ordered]@{kind=$span.kind; startQpc100ns=$inStart; endQpc100ns=$inEnd; durationMs=$duration / 10000.0}
            }
        })
        $minimumTone100ns = if ($Scenario -eq 'control') { 67500000L } else { 5000000L }
        if ($tone100ns -lt $minimumTone100ns -or $settledTone100ns -lt 2500000L) {
            throw "Insufficient confirmed digital output at $phase ($($tone100ns / 10000.0) ms in phase, $($settledTone100ns / 10000.0) ms in final 350 ms, $($unknown100ns / 10000.0) ms without packets)."
        }
        $gaps = @($phaseGaps | Where-Object { $_.startQpc100ns -lt [long]$tone[-1].endQpc100ns -and $_.endQpc100ns -gt [long]$tone[0].startQpc100ns })

        $meterEndpoint = $null
        if ($EndpointMeters) {
            $recent = @($meter | Where-Object { $_.scanOk -and
                [long]$_.qpc100ns -ge $settledStart -and ([long]$_.qpc100ns + [long][Math]::Ceiling([double]$_.sampleMs * 10000)) -le $end })
            $positive = @($recent | ForEach-Object render | Where-Object { $_.meterReads -gt 0 -and $_.peak -gt 0.001 } | Select-Object -ExpandProperty endpoint -Unique)
            if ($positive.Count -ne 1) { throw "The Windows session meter did not see exactly one live output at $phase" }
            $meterEndpoint = $positive[0]
            if (($knownMeters.ContainsKey($expected) -and $knownMeters[$expected] -ne $meterEndpoint) -or
                (!$knownMeters.ContainsKey($expected) -and $knownMeters.ContainsValue($meterEndpoint))) {
                throw "The Windows session meter disagrees with XAudio2 at $phase"
            }
            $knownMeters[$expected] = $meterEndpoint
        }

        [ordered]@{
            phase = $phase; output = $expected; meterEndpoint = $meterEndpoint; source = $settled[0].wave
            generatedPcmBytes = $settled[0].pcmBytes; wallMs = ($end - $start) / 10000.0
            toneMs = $tone100ns / 10000.0; settledToneMs = $settledTone100ns / 10000.0
            noPacketsMs = $unknown100ns / 10000.0; clockSeamMs = $clockSeams100ns / 10000.0
            internalGapMs = @($gaps | ForEach-Object durationMs); internalGaps = $gaps; phaseGaps = @($phaseGaps)
        }
        $previous = $expected
        $previousEnd = $end
    }
    [ordered]@{
        mode = $Scenario
        clock = [ordered]@{
            capturedFrameMs = [long]$capture.capturedFrames * 1000.0 / [int]$capture.rate
            firstToLastPacketMs = ([long]$capture.lastPacketEndQpc100ns - [long]$capture.firstQpc100ns) / 10000.0
            observerMs = ($captureEnd - $captureStart) / 10000.0
            meterQpcMinusElapsedMs = $meterClockDriftMs
            maxTimestampOverlapMs = [long]$capture.maxTimestampOverlap100ns / 10000.0
            maxPacketReadAgeMs = [long]$capture.maxPacketReadAge100ns / 10000.0
        }
        phases = @($results)
    }
}

$directory = (Resolve-Path -LiteralPath $AnalyzeDirectory).Path
$scenario = if ($Mode) { $Mode.ToLowerInvariant() } else { (Split-Path -Leaf $directory).ToLowerInvariant() }
if ($scenario -notin @('control', 'swap')) { throw 'Select -Mode Control or -Mode Swap.' }
Read-PhaseResults $directory $scenario | ConvertTo-Json -Depth 10
