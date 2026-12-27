# Exercise the race between the first XAudio2 output query and process shutdown.
# A clean log alone is insufficient. The former crash happened in CRT exit callbacks.
param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name,
    [string]$Root='D:\Games\idle_wow',
    [ValidateRange(1,100)][int]$Count=5
)
$ErrorActionPreference='Stop'
$run=Join-Path $Root "logs/wowunreal-shutdown/$Name"
$clientRoot=Join-Path $Root 'runtime/client-wowunreal'
$exe=Join-Path $clientRoot 'WowUnreal/Binaries/Win64/WowUnreal.exe'
$data=Join-Path $Root 'runtime/client-enUS-3.3.5a/Data'
if(Get-Process -Name WowUnreal,UnrealEditor,UnrealEditor-Cmd -ErrorAction SilentlyContinue){throw 'Another client or editor is running'}
if(!(Test-Path -LiteralPath $data -PathType Container)){throw 'Missing game data'}
$sha=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
New-Item -ItemType Directory -Path $run | Out-Null
$failures=0
foreach($index in 1..$Count){
    $trial=Join-Path $run $index
    New-Item -ItemType Directory -Path $trial | Out-Null
    $log=Join-Path $trial 'client.log'
    $arguments=@('-autoquitdelay=0','-ExecCmds="t.MaxFPS 4"',"-wowdata=`"$data`"",
        "-UserDir=`"$trial/user`"","-abslog=`"$log`"",'-windowed','-resx=800','-resy=600','-NoSplash','-unattended')
    $client=Start-Process -FilePath $exe -WorkingDirectory $clientRoot -ArgumentList $arguments -WindowStyle Hidden -PassThru
    try {
        if(!$client.WaitForExit(90000)){throw "Client timed out on trial $index"}
        $exitCode=$client.ExitCode
    }
    finally {
        if(!$client.HasExited){$client.Kill(); $client.WaitForExit()}
        $client.Dispose()
    }
    $lines=Get-Content -Raw -LiteralPath $log
    $references=[regex]::Matches($lines,'Shutting down audio device while (\d+) references')
    $counts=@(foreach($match in $references){[int]$match.Groups[1].Value})
    $checks=[ordered]@{
        audioStarted=$lines -match 'FMixerPlatformXAudio2::StartAudioStream'
        capped=$lines -match 't.MaxFPS = "4"'
        firstFrame=$lines -match '\[\s*1\]LogWowWorld: Requesting auto quit'
        audioStopped=$lines -match 'Display: Audio Device Manager Shutdown'
        noExtraHandles=@($counts | Where-Object {$_ -gt 1}).Count -eq 0
        cleanLog=$lines -notmatch ': (Warning|Error):|Ensure condition failed|Fatal error|Unhandled Exception'
        logClosed=$lines -match 'Log file closed,'
        cleanExit=$exitCode -eq 0
    }
    $failed=@($checks.Keys | Where-Object {!$checks[$_]})
    [ordered]@{sha=$sha; trial=$index; exitCode=('0x{0:X8}' -f $exitCode); references=$counts; checks=$checks} |
        ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$trial/result.json" -Encoding UTF8
    if($failed.Count){$failures++; Write-Warning "Trial $index failed on $($failed -join ', ')"}
    else {Write-Output "Trial $index passed"}
}
if($failures){throw "$failures of $Count shutdown checks failed. See $run"}
