[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name,
    [string]$Root = (Join-Path $PSScriptRoot '../../../../..'),
    [string]$Executable,
    [switch]$PrepareOnly
)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path -LiteralPath $Root).Path
$sourceData = (Resolve-Path -LiteralPath (Join-Path $Root 'runtime/client-enUS-3.3.5a/Data')).Path
$reader = (Resolve-Path -LiteralPath (Join-Path $Root 'build/wowunreal-ui-reader/Release/mpq-read.exe')).Path
if (!$PrepareOnly) {
    if (!$Executable) { $Executable = Join-Path $Root 'runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe' }
    $Executable = (Resolve-Path -LiteralPath $Executable).Path
}
$run = Join-Path $Root "logs/wowunreal-fonts/$Name"
if (Test-Path -LiteralPath $run) { throw "Choose a fresh run name. $run already exists." }

function Stage-Archives([string]$Data, [Collections.Generic.List[string]]$Staged) {
    foreach ($subdir in @('', 'enUS')) {
        $target = Join-Path $Data $subdir
        New-Item -ItemType Directory -Path $target -Force | Out-Null
        foreach ($archive in Get-ChildItem -LiteralPath (Join-Path $sourceData $subdir) -Filter '*.MPQ' -File) {
            $destination = Join-Path $target $archive.Name
            # StormLib opens the archive read-only. Link each archive and use private loose directories.
            New-Item -ItemType HardLink -Path $destination -Target $archive.FullName | Out-Null
            $Staged.Add($destination)
        }
    }
}

$show = @'
local variant, phase = '%VARIANT%', '%PHASE%'
local paths = {
    Override = [[Fonts\FRIZQT__.TTF]],
    Arial = [[Fonts\ARIALN.TTF]],
    Morpheus = [[Fonts\MORPHEUS.TTF]],
    Skurri = [[Fonts\SKURRI.TTF]]
}
local panel = CreateFrame('Frame', 'QAFontProfilePanel', UIParent)
panel:SetFrameStrata('DIALOG')
panel:SetSize(750, 220)
panel:SetPoint('CENTER', UIParent, 'CENTER', 0, 60)
local background = panel:CreateTexture(nil, 'BACKGROUND')
background:SetAllPoints(panel)
background:SetTexture(.03, .04, .06, 1)
local widths, labels = {}, {}
for index, name in ipairs({'Override', 'Arial', 'Morpheus', 'Skurri'}) do
    local y = -16 - (index - 1) * 50
    local tag = panel:CreateFontString(nil, 'OVERLAY')
    tag:SetPoint('TOPLEFT', 16, y)
    assert(tag:SetFont(paths.Arial, 16, '')==1)
    tag:SetText(name)
    local label = panel:CreateFontString(nil, 'OVERLAY')
    label:SetPoint('TOPLEFT', 160, y)
    assert(label:SetFont(paths[name], 28, '')==1)
    label:SetText('Wandering smith 47 - WWW iii')
    labels[name] = label
    widths[name] = label:GetStringWidth()
end
for _, name in ipairs({'Arial', 'Morpheus', 'Skurri'}) do
    assert((math.abs(widths.Override - widths[name]) < .05) == (name == variant), name)
end
print(string.format('FONT_PROFILE %s %s %.3f (Arial %.3f, Morpheus %.3f, Skurri %.3f)',
    phase, variant, widths.Override, widths.Arial, widths.Morpheus, widths.Skurri))
QAFontProfileWidth = function() return labels.Override:GetStringWidth() end
QAFontInitialWidth = widths.Override
QAFontReloadMarker = true
QAFontGate = CreateFont('QAFontProfileGate')
'@

function New-Scenario([string]$Output, [bool]$Reload) {
    $ready = 'PlayerFrame and PlayerFrame:IsVisible() and GameFontNormal and UIParent'
    $initial = if ($Reload) { 'Arial' } else { 'Morpheus' }
    $steps = @(
        @{op='lua_wait'; condition=$ready; timeout=75},
        @{op='lua'; code=$show.Replace('%VARIANT%', $initial).Replace('%PHASE%', 'before')},
        @{op='wait'; seconds=.5},
        @{op='capture'; name='01-before'}
    )
    if ($Reload) {
        $steps += @(
            @{op='lua_wait'; condition='QAFontGate:SetFont([[Fonts\QA_ProfileReload.ttf]], 12, "")==1'; timeout=160},
            @{op='lua'; code='assert(QAFontProfileWidth()==QAFontInitialWidth); ReloadUI()'},
            @{op='lua_wait'; condition="not QAFontReloadMarker and $ready"; timeout=40},
            @{op='lua'; code=$show.Replace('%VARIANT%', 'Skurri').Replace('%PHASE%', 'after')}
        )
    } else {
        $steps += @(
            @{op='lua_wait'; condition='QAFontGate:SetFont([[Fonts\QA_ProfilePeerReloaded.ttf]], 12, "")==1'; timeout=160},
            @{op='lua'; code='assert(QAFontProfileWidth()==QAFontInitialWidth); print("FONT_PROFILE peer still Morpheus")'}
        )
    }
    $steps += @(@{op='wait'; seconds=.5}, @{op='capture'; name='02-after'})
    @{description='Concurrent loose stock font profiles across ReloadUI'; character=''; offlineFixture='dwarf-warrior';
        output=$Output; steps=$steps}
}

function Wait-ClientFile([Diagnostics.Process[]]$Clients, [string]$Path) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    while (!(Test-Path -LiteralPath $Path -PathType Leaf)) {
        foreach ($client in $Clients) {
            if ($client.HasExited) { throw "Client exited with $($client.ExitCode) before creating $Path. See $run." }
        }
        if ($timer.Elapsed.TotalSeconds -gt 150) { throw "Timed out waiting for $Path. See $run." }
        Start-Sleep -Milliseconds 250
    }
}

$a = Join-Path $run 'a'
$b = Join-Path $run 'b'
$aData = Join-Path $a 'Data'
$bData = Join-Path $b 'Data'
$aFonts = Join-Path $aData 'Fonts'
$bFonts = Join-Path $b 'Fonts'
New-Item -ItemType Directory -Path $aFonts,$bFonts -Force | Out-Null
$aOverride = Join-Path $aFonts 'FRIZQT__.TTF'
$bOverride = Join-Path $bFonts 'FRIZQT__.TTF'
$replacement = Join-Path $run 'Skurri.ttf'
$sources = [ordered]@{'Fonts\ARIALN.TTF'=$aOverride; 'Fonts\MORPHEUS.TTF'=$bOverride; 'Fonts\SKURRI.TTF'=$replacement}
foreach ($resource in $sources.Keys) {
    $destination = $sources[$resource]
    & $reader $sourceData $resource $destination
    if ($LASTEXITCODE -ne 0 -or (Get-Item -LiteralPath $destination).Length -le 0) { throw "Cannot extract $resource." }
}

$scenarios = @{}
foreach ($profile in @($a, $b)) {
    $scenario = New-Scenario $profile ($profile -eq $a)
    $scenario | ConvertTo-Json -Depth 7 | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $profile 'steps.json')
    $scenarios[$profile] = $scenario
}
if ($PrepareOnly) { Get-Item -LiteralPath $run; return }

$clients = [Collections.Generic.List[Diagnostics.Process]]::new()
$stagedArchives = [Collections.Generic.List[string]]::new()
try {
    Stage-Archives $aData $stagedArchives
    Stage-Archives $bData $stagedArchives
    foreach ($profile in @($a, $b)) {
        $data = Join-Path $profile 'Data'
        $arguments = @('/Game/Maps/WowWorld?game=/Script/WowUnreal.WowViewerGameMode','-testscene=ui',
            "-wowdata=`"$data`"","-gameplayprobe=`"$profile/steps.json`"","-UserDir=`"$profile/user`"",
            "-abslog=`"$profile/client.log`"",'-offlinefixture=dwarf-warrior','-windowed','-ResX=1280','-ResY=900',
            '-nosplash','-nosound','-unattended')
        $clients.Add((Start-Process -FilePath $Executable -ArgumentList $arguments -WindowStyle Hidden -PassThru))
    }
    Wait-ClientFile $clients.ToArray() (Join-Path $a '01-before.png')
    Wait-ClientFile $clients.ToArray() (Join-Path $b '01-before.png')
    # Release each client from a Lua wait only after its next input is complete.
    Copy-Item -LiteralPath $replacement -Destination $aOverride -Force
    Copy-Item -LiteralPath $replacement -Destination (Join-Path $aFonts 'Ready.ttf')
    Move-Item -LiteralPath (Join-Path $aFonts 'Ready.ttf') -Destination (Join-Path $aFonts 'QA_ProfileReload.ttf')
    Wait-ClientFile $clients.ToArray() (Join-Path $a '02-after.png')
    Copy-Item -LiteralPath $replacement -Destination (Join-Path $bFonts 'Ready.ttf')
    Move-Item -LiteralPath (Join-Path $bFonts 'Ready.ttf') -Destination (Join-Path $bFonts 'QA_ProfilePeerReloaded.ttf')

    for ($index = 0; $index -lt $clients.Count; ++$index) {
        $client = $clients[$index]
        $profile = @($a, $b)[$index]
        if (!$client.WaitForExit(60000) -or $client.ExitCode -ne 0) { throw "Client failed at $profile. See $run." }
        $probe = Get-Content -Raw -LiteralPath (Join-Path $profile 'probe.json') | ConvertFrom-Json
        if (!$probe.passed -or $probe.completedSteps -ne $scenarios[$profile].steps.Count) { throw "Incomplete probe at $profile." }
        foreach ($imageName in @('01-before.png','02-after.png')) {
            if ((Get-Item -LiteralPath (Join-Path $profile $imageName)).Length -le 0) { throw "Empty capture $profile/$imageName." }
        }
        Select-String -LiteralPath (Join-Path $profile 'client.log') -Pattern 'FONT_PROFILE |Interface reload completed'
    }
} finally {
    foreach ($client in $clients) {
        if (!$client.HasExited) { $client.Kill(); $client.WaitForExit() }
        $client.Dispose()
    }
    foreach ($archive in $stagedArchives) {
        if (Test-Path -LiteralPath $archive -PathType Leaf) { Remove-Item -LiteralPath $archive }
    }
}
& (Join-Path $PSScriptRoot 'Check-FontFrames.ps1') -Path $run
Get-FileHash -LiteralPath $Executable -Algorithm SHA256
