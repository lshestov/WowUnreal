[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name,
    [string]$Root = (Join-Path $PSScriptRoot '../../../../..'),
    [string]$Executable,
    [ValidateRange(4,240)][int]$Trials = 60
)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path -LiteralPath $Root).Path
if (!$Executable) { $Executable = Join-Path $Root 'runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe' }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$traceTool = (Resolve-Path -LiteralPath (Join-Path $Root 'deps/UE_5.7/Engine/Binaries/ThirdParty/PresentMon/Win64/PresentMon-1.8.0-x64.exe')).Path
$sampleTool = (Resolve-Path -LiteralPath (Join-Path $Root 'logs/wowunreal-qa-tools/WindowProbe.exe')).Path
$stockData = (Resolve-Path -LiteralPath (Join-Path $Root 'runtime/client-enUS-3.3.5a/Data')).Path
$run = Join-Path $Root "logs/wowunreal-latency/$Name"
if (Test-Path -LiteralPath $run) { throw "Choose a fresh name. $run already exists." }
$data = Join-Path $run 'Data'
$addon = Join-Path $data 'Interface/AddOns/QAPresentationMarker'
New-Item -ItemType Directory -Path $addon -Force | Out-Null
@('## Interface: 30300', '## Title: QAPresentationMarker', 'QAPresentationMarker.lua') | Set-Content -Encoding Ascii -LiteralPath (Join-Path $addon 'QAPresentationMarker.toc')
$template = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'LatencyMarker.lua')
$linked = [Collections.Generic.List[string]]::new()
$report = [ordered]@{
    executable=$Executable; sha256=(Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash; status='started'; measurements=@()
}
try {
    foreach ($subdir in @('', 'enUS')) {
        $target = Join-Path $data $subdir
        New-Item -ItemType Directory -Path $target -Force | Out-Null
        foreach ($archive in Get-ChildItem -LiteralPath (Join-Path $stockData $subdir) -Filter '*.MPQ' -File) {
            $destination = Join-Path $target $archive.Name
            New-Item -ItemType HardLink -Path $destination -Target $archive.FullName | Out-Null
            $linked.Add($destination)
        }
    }
    $startDisplays = @(& $sampleTool --displays)
    if ($LASTEXITCODE) { throw 'Could not query the active physical display before testing.' }
    $startDisplays | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $run 'displays-before.csv')
    $position = 0
    foreach ($lag in @(0,1,0)) {
        $position++
        $folder = Join-Path $run "$position-lag-$lag"
        New-Item -ItemType Directory -Path $folder | Out-Null
        $log = Join-Path $folder 'client.log'
        $sampleCsv = Join-Path $folder 'samples.csv'
        $traceCsv = Join-Path $folder 'presents.csv'
        $session = "WowInput$([Guid]::NewGuid().ToString('N'))"
        $template.Replace('%TRIALS%', "$Trials").Replace('%LAG%', "$lag") |
            Set-Content -Encoding Ascii -LiteralPath (Join-Path $addon 'QAPresentationMarker.lua')
        $arguments = @('/Game/Maps/WowWorld?game=/Script/WowUnreal.WowViewerGameMode','-testscene=ui','-d3d12',
            "-wowdata=`"$data`"","-UserDir=`"$folder/user`"","-abslog=`"$log`"",'-offlinefixture=dwarf-warrior',
            '-windowed','-ResX=1280','-ResY=900','-nosound','-nosplash','-unattended','-WowPresentationProbe')
        $client = $null
        $trace = $null
        $traceLifecycle = 'not-started'
        try {
            # Matched sampling requires an already foreground fixture in each block.
            # The sampler never raises or activates a window in this mode.
            $client = Start-Process -FilePath $Executable -ArgumentList $arguments -WindowStyle Normal -PassThru
            # Attach before the first presents. Stop only our named session.
            $traceClock = [Diagnostics.Stopwatch]::StartNew()
            $trace = Start-Process -FilePath $traceTool -ArgumentList @('-process_id', "$($client.Id)", '-session_name', $session,
                '-qpc_time','-no_top','-terminate_on_proc_exit',
                '-output_file',"`"$traceCsv`"") -PassThru -WindowStyle Hidden `
                -RedirectStandardOutput (Join-Path $folder 'trace-stdout.log') -RedirectStandardError (Join-Path $folder 'trace-stderr.log')
            $deadline = [Diagnostics.Stopwatch]::StartNew()
            do {
                if ($client.HasExited -or $deadline.Elapsed.TotalSeconds -gt 75) {
                    throw "The offline client or latency addon did not become ready. See $folder."
                }
                Start-Sleep -Milliseconds 250
                $ready = (Test-Path -LiteralPath $log) -and (Select-String -Quiet -LiteralPath $log -Pattern "QA_LATENCY_READY lag=$lag refresh=\d+")
            } until ($ready)

            if ($client.HasExited) { throw 'Fixture exited early' }
            if ($trace.HasExited) { throw 'PresentMon exited before matched sampling' }
            $sample = Start-Process -FilePath $sampleTool -ArgumentList @('--measure-paired', "$($client.Id)", "$Trials", "`"$sampleCsv`"") `
                -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $folder 'sample-stderr.log')
            try {
                if (!$sample.WaitForExit(($Trials + 20) * 1000) -or $sample.ExitCode -ne 0) { throw "Display sampling failed. See $folder." }
            } finally {
                if (!$sample.HasExited) { $sample.Kill(); $sample.WaitForExit() }
                $sample.Dispose()
            }
            if (!$client.WaitForExit(20000) -or $client.ExitCode -ne 0 -or
                !(Select-String -Quiet -LiteralPath $log -Pattern "QA_LATENCY_DONE lag=$lag trials=$Trials")) {
                throw "The offline fixture did not acknowledge every key and exit cleanly. See $folder."
            }
            if ($trace.WaitForExit(2500)) {
                $traceLifecycle = 'exited-before-stop'
            } else {
                & $traceTool -session_name $session -terminate_existing *> (Join-Path $folder 'trace-stop.log')
                $traceLifecycle = 'named-session-stop'
                if (!$trace.WaitForExit(2500)) {
                    $remainingMs = [int][Math]::Max(1000, (12) * 1000 - $traceClock.ElapsedMilliseconds)
                    if (!$trace.WaitForExit($remainingMs)) {
                        $trace.Kill()
                        $trace.WaitForExit()
                        $traceLifecycle = 'collector-timeout'
                    } else { $traceLifecycle = 'ended-after-stop' }
                }
            }
            $stats = & (Join-Path $PSScriptRoot 'Measure-WindowLatency.ps1') -SamplesCsv $sampleCsv -PresentsCsv $traceCsv -ExpectedTrials $Trials
            $stats | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $folder 'latency-report.json')
            $result = $stats | ConvertFrom-Json
            $nativeMatching = $true
            $nativeQpc = @{}
            foreach ($phase in @('ready', 'done')) {
                $pattern = "latency-$phase-lag$lag pid=$($client.Id) rhi=D3D12 r\.VSync=1 .*r\.FinishCurrentFrame=$lag fixLagSupported=1 swapChain=DXGI address=(0x[0-9a-f]+) qpc=(\d+) bufferCount=3 "
                $lines = @(Select-String -LiteralPath $log -Pattern $pattern)
                if ($lines.Count -ne 1 -or !$result.trace.targetChain) { $nativeMatching = $false; continue }
                $groups = $lines[0].Matches[0].Groups
                $nativeQpc[$phase] = [long]$groups[2].Value
                $nativeChain = [Convert]::ToUInt64($groups[1].Value.Substring(2), 16)
                $traceChain = [Convert]::ToUInt64($result.trace.targetChain.Substring(2), 16)
                if ($nativeChain -ne $traceChain) { $nativeMatching = $false }
            }
            if ($nativeMatching -and ($nativeQpc['ready'] -ge $result.samples[0].inputBefore -or
                $nativeQpc['done'] -le $result.samples[-1].firstNew)) { $nativeMatching = $false }
            $report.measurements += @{position=$position; gxFixLag=$lag; traceLifecycle=$traceLifecycle;
                traceExitCode=$trace.ExitCode; nativeReceiptMatched=$nativeMatching; result=$result}
        } finally {
            if ($client -and !$client.HasExited) { $client.Kill(); $client.WaitForExit() }
            if ($trace -and !$trace.HasExited -and !$trace.WaitForExit(2000)) {
                & $traceTool -session_name $session -terminate_existing *> (Join-Path $folder 'trace-stop.log')
                if (!$trace.WaitForExit(2000)) { $trace.Kill(); $trace.WaitForExit() }
            }
            if ($trace) { $trace.Dispose() }
            if ($client) { $client.Dispose() }
        }
    }
    $endDisplays = @(& $sampleTool --displays)
    if ($LASTEXITCODE) { throw 'Could not query the active physical display after testing.' }
    $endDisplays | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $run 'displays-after.csv')
    if (Compare-Object $startDisplays $endDisplays) { throw 'The physical display settings changed during the comparison.' }
    $traceRecorded = @($report.measurements | Where-Object {
        $_.result.trace.completeTimeWindow -and $_.result.trace.nonUnitSync -eq 0 -and $_.result.trace.targetChain -and
        $_.result.trace.displayedWithTiming -gt 0
    }).Count -eq $report.measurements.Count
    $minimumPairs = [int][Math]::Ceiling($Trials / 2.0)
    $eligible = @($report.measurements | Where-Object {
        $_.nativeReceiptMatched -and $_.result.foregroundSamples -eq $Trials -and
        $_.result.trace.uniqueSingleFrameJoins -ge $minimumPairs -and
        @($_.result.trace.presentModes).Count -eq 1 -and $_.result.trace.presentModes[0]
    })
    $modes = @($eligible | ForEach-Object { $_.result.trace.presentModes[0] } | Sort-Object -Unique)
    $report.status = if ($traceRecorded -and $eligible.Count -eq 3 -and $modes.Count -eq 1) {
        'matched-single-frame-comparison'
    } else {
        'desktop-complete-without-matched-comparison'
    }
} catch {
    $report.status = 'failed'
    $report.error = $_.Exception.Message
    throw
} finally {
    foreach ($link in $linked) {
        if (Test-Path -LiteralPath $link -PathType Leaf) { Remove-Item -LiteralPath $link }
    }
    $report | ConvertTo-Json -Depth 12 | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $run 'run-report.json')
}
