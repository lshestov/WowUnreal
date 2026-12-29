param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name,
    [string]$Root = (Join-Path $PSScriptRoot '../../../..'),
    [string]$Spec = '346-main-menu-addon-offline.json'
)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path -LiteralPath $Root).Path
$Executable = Join-Path $Root 'runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe'
$Executable = (Resolve-Path -LiteralPath $Executable).Path
if (Get-Process -Name WowUnreal,UnrealEditor,UnrealEditor-Cmd -ErrorAction SilentlyContinue) {
    throw 'Another client or editor is running.'
}

$sourceData = (Resolve-Path -LiteralPath (Join-Path $Root 'runtime/client-enUS-3.3.5a/Data')).Path
$run = Join-Path $Root "logs/wowunreal-hud/$Name"
if (Test-Path -LiteralPath $run) { throw 'Choose a new capture name.' }
$scenario = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot $Spec) | ConvertFrom-Json
$fixture = $scenario.qaAddonFixture
$addonName = 'QAAddonMemoryProbe'
if ($fixture.name -cne $addonName -or !$fixture.toc -or !$fixture.lua -or $scenario.offlineFixture -ne 'dwarf-warrior') {
    throw 'The scenario is missing its expected offline fixture.'
}

$data = Join-Path $run 'Data'
foreach ($locale in @('', 'enUS')) {
    $from = if ($locale) { Join-Path $sourceData $locale } else { $sourceData }
    $to = if ($locale) { Join-Path $data $locale } else { $data }
    New-Item -ItemType Directory -Path $to -Force | Out-Null
    foreach ($archive in Get-ChildItem -LiteralPath $from -File -Filter '*.MPQ') {
        $copy = Join-Path $to $archive.Name
        New-Item -ItemType HardLink -Path $copy -Target $archive.FullName | Out-Null
    }
}

$addon = Join-Path $data "Interface/AddOns/$addonName"
New-Item -ItemType Directory -Path $addon -Force | Out-Null
[IO.File]::WriteAllText((Join-Path $addon "$addonName.toc"), $fixture.toc)
[IO.File]::WriteAllText((Join-Path $addon "$addonName.lua"), $fixture.lua)
$scenario.PSObject.Properties.Remove('qaAddonFixture')
$scenario | Add-Member -NotePropertyName output -NotePropertyValue $run
$spec = Join-Path $run 'steps.json'
$log = Join-Path $run 'client.log'
$user = Join-Path $run 'user'
$scenario | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 -LiteralPath $spec

$arguments = @(
    '/Game/Maps/WowWorld?game=/Script/WowUnreal.WowViewerGameMode', '-testscene=ui', '-offlinefixture=dwarf-warrior',
    "-wowdata=`"$data`"", "-gameplayprobe=`"$spec`"", "-UserDir=`"$user`"", "-abslog=`"$log`"",
    '-windowed', '-ResX=1280', '-ResY=900', '-nosplash', '-unattended', '-nosound'
)
$client = Start-Process -FilePath $Executable -ArgumentList $arguments -WindowStyle Hidden -PassThru
try {
    if (!$client.WaitForExit(360000)) { throw "Offline memory HUD timed out. See $run." }
    if ($client.ExitCode -ne 0) { throw "Offline memory HUD failed with exit $($client.ExitCode). See $run." }
    $report = Get-Content -Raw -LiteralPath (Join-Path $run 'probe.json') | ConvertFrom-Json
    if (!$report.passed -or $report.completedSteps -ne $scenario.steps.Count) { throw "Incomplete HUD scenario. See $run." }
    $errorLine = Select-String -LiteralPath $log -Pattern '^(?:\[[^\]]*\]\s*){0,2}Log\w+:\s*(?:Error|Fatal):',
        '^(?:\[[^\]]*\]\s*){0,2}LogWow(?:Event|Frame):\s*Warning:\s*(?:OnUpdate error |Failed to (?:read|parse|create) UI texture:|Template .* not found for frame )' |
        Select-Object -First 1
    if ($errorLine) { throw "Offline HUD error at client.log line $($errorLine.LineNumber). See $run." }
    if (!(Select-String -Quiet -LiteralPath $log -Pattern 'Log file closed')) { throw "Incomplete client log. See $run." }
    if (!(Select-String -Quiet -LiteralPath $log -Pattern 'QA_ADDON_MEMORY tooltip-cycle-passed')) {
        throw "Missing completed tooltip cycle in $log."
    }
    foreach ($capture in $scenario.steps | Where-Object op -eq 'capture') {
        if (!(Test-Path -LiteralPath (Join-Path $run ($capture.name + '.png')) -PathType Leaf)) {
            throw "Missing HUD capture $($capture.name). See $run."
        }
    }
    $report
} finally {
    if (!$client.HasExited) { $client.Kill(); $client.WaitForExit() }
    $client.Dispose()
}
