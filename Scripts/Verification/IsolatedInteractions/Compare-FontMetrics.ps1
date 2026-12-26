param(
    [switch]$Wrapping,
    [string]$Reference,
    [Parameter(Mandatory)][string]$UnrealRun,
    [ValidateRange(0.0, 1000.0)][double]$Tolerance = 0.05,
    [string]$OutputCsv = (Join-Path $UnrealRun 'font-metrics.csv')
)

$ErrorActionPreference = 'Stop'
if (!$Reference) {
    $file = if ($Wrapping) { 'font-wrapping-12340.txt' } else { 'font-metrics-12340.txt' }
    $Reference = Join-Path $PSScriptRoot $file
}
$culture = [Globalization.CultureInfo]::InvariantCulture
$fields = @('Width', 'Height', 'StringWidth', 'StringHeight')
$scales = @('1.00', '0.75', '1.25')

function Read-Metrics([string]$Text, [string]$Source) {
    $number = '-?\d+\.\d+'
    $metricFields = ($fields | ForEach-Object { "\|(?<${_}>$number)" }) -join ''
    $pattern = 'FONT\|(?<Case>[a-z][a-z0-9_-]*)\|(?<Scale>\d+\.\d+)' + $metricFields + '(?=["\s]|$)'
    $metrics = [ordered]@{}
    foreach ($match in [regex]::Matches($Text, $pattern)) {
        $case = $match.Groups['Case'].Value
        $scale = $match.Groups['Scale'].Value
        $key = "$case|$scale"
        if ($metrics.Contains($key)) { throw "Duplicate metric $key in $Source" }
        $row = @{ Case = $case; Scale = $scale }
        foreach ($field in $fields) {
            $row[$field] = [double]::Parse($match.Groups[$field].Value, $culture)
        }
        $metrics.Add($key, $row)
    }
    return $metrics
}

$stockFile = Get-Content -Raw -LiteralPath $Reference
if ($stockFile.StartsWith('FONT|')) {
    $stock = $stockFile
} else {
    $stock = [regex]::Match($stockFile, '(?ms)^PetNameReferenceResult\s*=\s*\{.*?(?=^\w+\s*=|\z)').Value
    if ($stock -notmatch '\["complete"\]\s*=\s*true' -or
        $stock -notmatch '\["build"\]\s*=\s*"?12340"?,\s*' -or
        $stock -match '\["error"\]\s*=') {
        throw 'Expected a completed capture from client build 12340.'
    }
    if ($stock -notmatch '\["configuredResolution"\]\s*=\s*"1024x768"') {
        throw 'Expected a 1024x768 stock reference.'
    }
}

$probe = Get-Content -Raw -LiteralPath (Join-Path $UnrealRun 'probe.json') | ConvertFrom-Json
$scenario = Get-Content -Raw -LiteralPath (Join-Path $UnrealRun 'steps.json') | ConvertFrom-Json
if (-not $probe.passed -or $probe.completedSteps -ne $scenario.steps.Count) {
    throw 'The Unreal HUD capture did not complete.'
}
Add-Type -AssemblyName System.Drawing
foreach ($name in @('01-font-scale100', '02-font-scale075', '03-font-scale125')) {
    $path = (Resolve-Path -LiteralPath (Join-Path $UnrealRun "$name.png")).ProviderPath
    $image = [Drawing.Image]::FromFile($path)
    try {
        if ($image.Width -ne 1024 -or $image.Height -ne 768) {
            throw "$name.png is $($image.Width)x$($image.Height). Expected 1024x768."
        }
    } finally {
        $image.Dispose()
    }
}

$expected = Read-Metrics $stock $Reference
$logPath = Join-Path $UnrealRun 'client.log'
$actual = Read-Metrics (Get-Content -Raw -LiteralPath $logPath) $logPath
$cases = @($expected.Values | Select-Object -ExpandProperty Case -Unique)
$count = if ($Wrapping) { 88 } else { 20 }
if ($cases.Count -ne $count -or $expected.Count -ne $count * $scales.Count) {
    throw "Expected $count stock cases at each of the three scales."
}

$rows = foreach ($scale in $scales) {
    foreach ($case in $cases) {
        $key = "$case|$scale"
        if (!$expected.Contains($key)) { throw "Missing reference metric $key" }
        if (!$actual.Contains($key)) { throw "Missing Unreal metric $key" }
        $row = [ordered]@{ Case = $case; Scale = $scale; Result = 'Pass' }
        foreach ($field in $fields) {
            $stockValue = $expected[$key][$field]
            $unrealValue = $actual[$key][$field]
            $delta = [Math]::Round($unrealValue - $stockValue, 4)
            $row["Stock$field"] = $stockValue.ToString('0.0000', $culture)
            $row["Unreal$field"] = $unrealValue.ToString('0.0000', $culture)
            $row["Delta$field"] = $delta.ToString('0.0000', $culture)
            if ([Math]::Abs($delta) -gt $Tolerance) { $row.Result = 'Diff' }
        }
        [pscustomobject]$row
    }
}
if ($actual.Count -ne $rows.Count) { throw 'Unexpected extra metrics in the Unreal log.' }

$rows | Export-Csv -NoTypeInformation -LiteralPath $OutputCsv
$rows | Format-Table Case, Scale, DeltaWidth, DeltaHeight, DeltaStringWidth, DeltaStringHeight, Result -AutoSize | Out-Host
$differences = @($rows | Where-Object Result -eq 'Diff').Count
Write-Host "$($rows.Count - $differences)/$($rows.Count) rows within ±$Tolerance UI units. CSV $OutputCsv"
if ($differences) { throw "$differences FontString rows exceed the tolerance." }
