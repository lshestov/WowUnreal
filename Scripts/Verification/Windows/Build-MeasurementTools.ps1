# Run in a VS 2022 x64 developer PowerShell with the Windows SDK.
[CmdletBinding()]
param([string]$Root = (Join-Path $PSScriptRoot '../../../../..'))
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path -LiteralPath $Root).Path
$compiler = (Get-Command cl.exe -CommandType Application).Source
$directory = Join-Path $Root 'logs/wowunreal-qa-tools'
New-Item -Path $directory -ItemType Directory -Force | Out-Null
Push-Location -LiteralPath $directory
try {
    $source = Join-Path $PSScriptRoot 'WindowProbe.cpp'
    & $compiler /nologo /std:c++17 /EHsc /O2 /W4 /WX $source /link d3d11.lib dxgi.lib user32.lib
    if ($LASTEXITCODE) { throw 'Compile failed for WindowProbe' }
} finally {
    Pop-Location
}
