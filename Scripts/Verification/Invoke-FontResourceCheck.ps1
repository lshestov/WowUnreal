param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name,
    [string]$Root = (Join-Path $PSScriptRoot '../../../..'),
    [string]$MpqReader,
    [ValidateRange(800,7680)][int]$ResX = 1280,
    [ValidateRange(600,4320)][int]$ResY = 900
)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path -LiteralPath $Root).ProviderPath
$data = (Resolve-Path -LiteralPath (Join-Path $Root 'runtime/client-enUS-3.3.5a/Data')).ProviderPath
if (!$MpqReader) {
    $MpqReader = Join-Path $Root 'build/wowunreal-ui-reader/Release/mpq-read.exe'
}
if (!(Test-Path -LiteralPath $MpqReader -PathType Leaf)) {
    throw "MPQ reader not found at $MpqReader. Pass -MpqReader with an mpq-read executable taking Data directory, MPQ entry and output path."
}
$reader = (Resolve-Path -LiteralPath $MpqReader).ProviderPath

$interface = Join-Path $data 'Interface'
$addons = Join-Path $interface 'AddOns'
$fixture = Join-Path $addons 'WowUnrealFontAuditFixture'
if (Get-Item -LiteralPath $fixture -Force -ErrorAction SilentlyContinue) {
    throw "The font fixture directory already exists. Preserved $fixture."
}

$createdDirectories = [Collections.Generic.List[string]]::new()
$createdFiles = [ordered]@{}
try {
    foreach ($directory in @($interface, $addons, $fixture)) {
        $existing = Get-Item -LiteralPath $directory -Force -ErrorAction SilentlyContinue
        if ($existing -and $directory -ne $fixture) {
            if (!$existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Expected an ordinary directory at $directory."
            }
        } else {
            New-Item -ItemType Directory -Path $directory -ErrorAction Stop | Out-Null
            $createdDirectories.Add($directory)
        }
    }

    $resources = @{ A = 'Fonts\ARIALN.TTF'; B = 'Fonts\MORPHEUS.TTF' }
    foreach ($folder in 'A', 'B') {
        $directory = Join-Path $fixture $folder
        New-Item -ItemType Directory -Path $directory -ErrorAction Stop | Out-Null
        $createdDirectories.Add($directory)
        $output = Join-Path $directory 'Shared.ttf'
        & $reader $data $resources[$folder] $output
        $exitCode = $LASTEXITCODE
        $extracted = Get-Item -LiteralPath $output -Force -ErrorAction SilentlyContinue
        if ($extracted -and !$extracted.PSIsContainer -and !($extracted.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            $createdFiles[$output] = (Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash
        }
        if ($exitCode -ne 0 -or !$createdFiles.Contains($output) -or $extracted.Length -eq 0) {
            throw "Could not extract $($resources[$folder]) from the local MPQ archives."
        }
    }

    $capture = @{
        Name = $Name
        Root = $Root
        Spec = 'IsolatedInteractions/font-resources-offline.json'
        ResX = $ResX
        ResY = $ResY
    }
    & (Join-Path $PSScriptRoot 'Invoke-OfflineHudCapture.ps1') @capture
}
finally {
    $ordinaryDirectories = $true
    foreach ($directory in @($interface, $addons) + $createdDirectories) {
        $item = Get-Item -LiteralPath $directory -Force -ErrorAction SilentlyContinue
        if ($item -and (!$item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint))) {
            $ordinaryDirectories = $false
            break
        }
    }
    if ($ordinaryDirectories) {
        foreach ($file in $createdFiles.Keys) {
            $item = Get-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
            if ($item -and !$item.PSIsContainer -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -and
                (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -eq $createdFiles[$file]) {
                Remove-Item -LiteralPath $file
            }
        }
        for ($i = $createdDirectories.Count - 1; $i -ge 0; --$i) {
            $directory = $createdDirectories[$i]
            if ((Test-Path -LiteralPath $directory -PathType Container) -and
                !(Get-ChildItem -LiteralPath $directory -Force | Select-Object -First 1)) {
                [IO.Directory]::Delete($directory)
            }
        }
    }
}
