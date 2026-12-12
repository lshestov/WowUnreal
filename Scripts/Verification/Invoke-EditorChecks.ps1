# Runs an already built Windows editor against the local data, without opening the editor UI.
[CmdletBinding()]
param(
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name = (Get-Date -Format 'yyyyMMdd-HHmmss'),
    [string]$Root = (Split-Path (Split-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) -Parent) -Parent),
    [ValidatePattern('^WowUnreal(?:\.[a-zA-Z0-9_]+)*$')][string[]]$Tests = @(
        'WowUnreal.Hud.ServerSpellCooldown', 'WowUnreal.Hud.Tutorials',
        'WowUnreal.Input.NativeKeyBindings', 'WowUnreal.Network.ContactList',
        'WowUnreal.World.ExhaustedCorpseDoesNotRequestLoot',
        'WowUnreal.Hud.CorpseLootAssignments', 'WowUnreal.Hud.RealmAddonLoading',
        'WowUnreal.Parser.BLP.DxtTexture', 'WowUnreal.Parser.M2.TreeModel'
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
# Both the BLP resource check and the minimap entry test need a graphics device.
# Match the leaves and their parent groups, including the complete project run.
$graphicsTests = 'WowUnreal.Assets.BlpDistinctResources', 'WowUnreal.Hud.MinimapWorldEntry'
$needsGraphics = $selected | Where-Object { $graphicsTests -contains $_ -or ($graphicsTests -like "$_.*") }
$renderer = if ($needsGraphics) { '-d3d12', '-RenderOffscreen' } else { '-NullRHI' }
# The editor performance toolbar requires the interactive Compile menu.
# The Home panel polls an external connectivity URL while automation is running.
# Omit its widget and the unused curve editor, leaving project HTTP diagnostics intact.
# en-US is scoped to the test process for UE 5.7's locale-dependent structured logging self-test.
$arguments = @(
    ('"{0}"' -f $project)
    $renderer
    '-NoSound', '-Unattended', '-NoSplash', '-NoP4',
    '-DisablePlugins=EditorPerformance,EaseCurveTool', '-ini:Engine:[ConsoleVariables]:HomeScreen.EnableHomeScreen=0',
    "-Locale=$Locale", ('-UserDir="{0}"' -f $user),
    ('-abslog="{0}/editor.log"' -f $run), ('-ReportExportPath="{0}/report"' -f $run),
    ('-wowdata="{0}"' -f $data), ('-ExecCmds="Automation RunTests {0}"' -f ($selected -join '+')),
    '-TestExit="Automation Test Queue Empty"'
)
$process = Start-Process -FilePath $editor -ArgumentList $arguments -WindowStyle Hidden -PassThru
try {
    if (!$process.WaitForExit(900000)) { throw "Editor timeout. See $run" }
    $exitCode = $process.ExitCode
} finally {
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $process.Dispose()
}
$index = Join-Path $run 'report/index.json'
if (!(Test-Path -LiteralPath $index)) { throw "Editor exited with $exitCode without a test report. See $run" }
$report = Get-Content -Raw -LiteralPath $index | ConvertFrom-Json
$missing = foreach ($test in $selected) {
    if ($report.tests.fullTestPath -notcontains $test -and !($report.tests.fullTestPath -like "$test.*")) { $test }
}
Write-Output "$($report.succeeded) passed, $($report.succeededWithWarnings) with warnings, $($report.failed) failed. $run"
if ($exitCode -or $missing -or !$report.succeeded -or $report.succeededWithWarnings -or $report.failed -or $report.notRun -or $report.inProcess) {
    $issues = $report.tests | Where-Object { $_.state -ne 'Success' -or $_.warnings -or $_.errors }
    throw "Editor exit $exitCode. Missing [$($missing -join ', ')]. Inspect [$($issues.fullTestPath -join ', ')]. See $run"
}
