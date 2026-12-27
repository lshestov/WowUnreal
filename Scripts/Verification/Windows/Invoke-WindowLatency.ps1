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
            '-windowed','-ResX=1280','-ResY=900','-nosound','-nosplash','-unattended')
        $client = $null
        $trace = $null
        $traceLifecycle = 'not-started'
        try {
            # The sampler checks ownership and visibility before posting to this
            # HWND. It neither activates the game nor sends system-wide input.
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
            $sample = Start-Process -FilePath $sampleTool -ArgumentList @('--measure', "$($client.Id)", "$Trials", "`"$sampleCsv`"") `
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
            $report.measurements += @{position=$position; gxFixLag=$lag; traceLifecycle=$traceLifecycle;
                traceExitCode=$trace.ExitCode; result=($stats | ConvertFrom-Json)}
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
        $_.result.trace.completeTimeWindow -and $_.result.trace.nonVSync -eq 0 -and $_.result.trace.targetChain -and
        $_.result.trace.displayedWithTiming -gt 0
    }).Count -eq $report.measurements.Count
    $report.status = if ($traceRecorded) { 'desktop-complete-with-etw' } else { 'desktop-complete-with-incomplete-etw' }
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
