# Runs an already built Windows editor against the local data, without opening the editor UI.
[CmdletBinding()]
param(
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name = (Get-Date -Format 'yyyyMMdd-HHmmss'),
    [string]$Root = (Split-Path (Split-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) -Parent) -Parent),
    [ValidatePattern('^WowUnreal(?:\.[a-zA-Z0-9_]+)*$')][string[]]$Tests = @(
        'WowUnreal.Hud.ServerSpellCooldown', 'WowUnreal.Hud.Tutorials',
        'WowUnreal.Input.NativeKeyBindings', 'WowUnreal.Network.ContactList',
        'WowUnreal.World.ExhaustedCorpseDoesNotRequestLoot'
    ),
    [ValidatePattern('^[a-zA-Z-]+$')][string]$Locale = 'en-US'
)
$ErrorActionPreference = 'Stop'
if (Get-Process -Name WowUnreal,UnrealEditor,UnrealEditor-Cmd,UnrealBuildTool -ErrorAction SilentlyContinue) {
    throw 'Another client, build or editor is running.'
}
$editor = (Resolve-Path -LiteralPath (Join-Path $Root 'deps/UE_5.7/Engine/Binaries/Win64/UnrealEditor-Cmd.exe')).Path
$project = (Resolve-Path -LiteralPath (Join-Path $Root 'build/wowunreal-x64/project/WowUnreal.uproject')).Path
$data = (Resolve-Path -LiteralPath (Join-Path $Root 'runtime/client-enUS-3.3.5a/Data')).Path
$run = Join-Path $Root "logs/wowunreal-editor/$Name"
$user = Join-Path $Root "runtime/private/wowunreal-editor/$Name"
if ((Test-Path -LiteralPath $run) -or (Test-Path -LiteralPath $user)) { throw 'Choose a new run name.' }
New-Item -ItemType Directory -Path $run,$user | Out-Null
$selected = @($Tests | Sort-Object -Unique)
if (!$selected.Count) { throw 'Select at least one test or test group.' }
# The editor performance toolbar requires the interactive Compile menu. NullRHI has no toolbar.
# en-US is scoped to the test process for UE 5.7's locale-dependent structured logging self-test.
$arguments = @(
    ('"{0}"' -f $project), '-NullRHI', '-NoSound', '-Unattended', '-NoSplash', '-NoP4',
    '-DisablePlugins=EditorPerformance', "-Locale=$Locale", ('-UserDir="{0}"' -f $user),
    ('-abslog="{0}/editor.log"' -f $run), ('-ReportExportPath="{0}/report"' -f $run),
    ('-wowdata="{0}"' -f $data), ('-ExecCmds="Automation RunTests {0}"' -f ($selected -join '+')),
    '-TestExit="Automation Test Queue Empty"'
)
$process = Start-Process -FilePath $editor -ArgumentList $arguments -WindowStyle Hidden -PassThru
try {
    if (!$process.WaitForExit(900000)) { throw "Editor timeout. See $run" }
    if ($process.ExitCode) { throw "Editor exited with $($process.ExitCode). See $run" }
} finally {
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $process.Dispose()
}
$report = Get-Content -Raw -LiteralPath (Join-Path $run 'report/index.json') | ConvertFrom-Json
$missing = foreach ($test in $selected) {
    if ($report.tests.fullTestPath -notcontains $test -and !($report.tests.fullTestPath -like "$test.*")) { $test }
}
Write-Output "$($report.succeeded) passed, $($report.succeededWithWarnings) with warnings, $($report.failed) failed. $run"
if ($missing -or !$report.succeeded -or $report.succeededWithWarnings -or $report.failed -or $report.notRun -or $report.inProcess) {
    throw "Editor checks require a clean pass. Missing tests or groups [$($missing -join ', ')]. See $run"
}
