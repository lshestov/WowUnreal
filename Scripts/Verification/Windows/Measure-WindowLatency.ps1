[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$SamplesCsv,
    [Parameter(Mandatory)][string]$PresentsCsv,
    [Parameter(Mandatory)][ValidateRange(1,500)][int]$ExpectedTrials
)

$ErrorActionPreference = 'Stop'
function Stats([double[]]$Values, [int]$Rounding = 0) {
    if (!$Values.Count) { return [ordered]@{count=0; median=$null; p95=$null} }
    $sorted = @($Values | Sort-Object)
    $n = $sorted.Count
    $middle = [int][Math]::Floor($n / 2)
    $med = if ($n % 2) { $sorted[$middle] } else { ($sorted[$middle - 1] + $sorted[$middle]) / 2 }
    $high = $sorted[[int][Math]::Ceiling(.95 * $n) - 1]
    if ($Rounding -lt 0) { return [ordered]@{count=$n; median=[Math]::Floor(1000 * $med) / 1000; p95=[Math]::Floor(1000 * $high) / 1000} }
    if ($Rounding -gt 0) { return [ordered]@{count=$n; median=[Math]::Ceiling(1000 * $med) / 1000; p95=[Math]::Ceiling(1000 * $high) / 1000} }
    [ordered]@{count=$n; median=[Math]::Round($med, 3); p95=[Math]::Round($high, 3)}
}

$samples = @(Import-Csv -LiteralPath $SamplesCsv)
if ($samples.Count -ne $ExpectedTrials -or ($samples.Trial -join ',') -ne ((1..$ExpectedTrials) -join ',')) {
    throw 'The input instrument did not return every requested trial.'
}
$fixturePids = @($samples.PID | Sort-Object -Unique)
$clocks = @($samples.QpcFrequency | Sort-Object -Unique)
$displays = @($samples.Display | Sort-Object -Unique)
if ($fixturePids.Count -ne 1 -or $clocks.Count -ne 1 -or [long]$clocks[0] -le 0 -or $displays.Count -ne 1) {
    throw 'The instrument changed the process, clock, or display mid-run.'
}
$tickMs = 1000.0 / [long]$clocks[0]
$oldSchema = 'LastOldDesktopQpc' -notin $samples[0].PSObject.Properties.Name
$begin = [long]$samples[0].InputBeforeQpc
$end = [long]$samples[-1].SampleQpc
$priorObserved = [long]0
$bounds = foreach ($row in $samples) {
    $trial = [int]$row.Trial
    $before = [long]$row.InputBeforeQpc
    $after = [long]$row.InputAfterQpc
    $new = [long]$row.DesktopUpdateQpc
    $observed = [long]$row.SampleQpc
    if ($row.Color -ne @('red','green')[$trial % 2] -or $row.Status -eq 'timeout' -or
        $before -lt $priorObserved -or $after -lt $before -or $new -lt $before -or $observed -lt $new) {
        throw "Inconsistent input or color timeline on trial $trial."
    }
    $priorObserved = $observed
    $old = if ($oldSchema) { 0 } else { [long]$row.LastOldDesktopQpc }
    if (!$oldSchema -and ($old -le 0 -or $old -ge $new -or [int]$row.UpdatesBetweenColors -lt 1 -or
        [int]$row.UnknownUpdatesBetweenColors -ge [int]$row.UpdatesBetweenColors)) {
        throw "Inconsistent transition interval on trial $trial."
    }
    $single = !$oldSchema -and $row.Status -eq 'single-frame' -and [int]$row.UpdatesBetweenColors -eq 1 -and
        [int]$row.UnknownUpdatesBetweenColors -eq 0 -and [int]$row.AccumulatedSinceInput -eq 1
    $historicalSingle = $oldSchema -and $row.Status -eq 'displayed' -and [int]$row.AccumulatedSinceInput -eq 1
    $left = if ($single) { $new } else { [Math]::Max($before, $old) }
    $low = [Math]::Max(0.0, ($left - $after) * $tickMs)
    $high = ($new - $before) * $tickMs
    [pscustomobject]@{
        trial=$trial; lowerMs=$low; upperMs=$high; widthMs=$high-$low; inputBefore=$before; inputAfter=$after;
        lastOld=$old; firstNew=$new; confirmedSingleFrame=$single; historicalSingleFrame=$historicalSingle;
        foreground=$row.Foreground; etwCandidateCount=0; etwUniqueNearNew=$null
    }
}

$inv = [Globalization.CultureInfo]::InvariantCulture
$allEtw = @(Import-Csv -LiteralPath $PresentsCsv)
$events = @(foreach ($row in $allEtw) {
    if ($row.ProcessID -ne $fixturePids[0]) { throw 'PresentMon returned a row for a process other than the fixture.' }
    $qpc = [long]$row.QPCTime
    if ($row.Runtime -ne 'DXGI' -or $qpc -lt $begin -or $qpc -gt $end) { continue }
    $delay = if ($row.msUntilDisplayed) { [double]::Parse($row.msUntilDisplayed, $inv) } else { 0 }
    [pscustomobject]@{
        present=$qpc; display=$qpc + [long][Math]::Round($delay / $tickMs); dropped=($row.Dropped -ne '0');
        mode=$row.PresentMode; chain=$row.SwapChainAddress; sync=[int]$row.SyncInterval; delay=$delay
    }
})
$chains = @($events | Group-Object chain | ForEach-Object { @{address=$_.Name; events=$_.Count} })
$attributedChain = if ($chains.Count -eq 1) { $chains[0].address } else { $null }
$etwFirst = $null
$etwLast = $null
if ($attributedChain) {
    $chainTrace = @($allEtw | Where-Object { $_.Runtime -eq 'DXGI' -and $_.SwapChainAddress -eq $attributedChain })
    $elapsed = $chainTrace | ForEach-Object { [long]$_.QPCTime } | Measure-Object -Minimum -Maximum
    $etwFirst = [long]$elapsed.Minimum
    $etwLast = [long]$elapsed.Maximum
}
$displayed = @($events | Where-Object { !$_.dropped -and $_.delay -gt 0 })
$windowTolerance = 1.0 / $tickMs
foreach ($trial in $bounds) {
    if (!$attributedChain) { break }
    $from = [Math]::Max($trial.inputBefore, $trial.lastOld)
    $inside = @($displayed | Where-Object {
        $_.present -ge $trial.inputBefore -and $_.display -ge ($from - $windowTolerance) -and
        $_.display -le ($trial.firstNew + $windowTolerance)
    })
    $trial.etwCandidateCount = $inside.Count
    if ($trial.confirmedSingleFrame -or $trial.historicalSingleFrame) {
        $nearNew = @($inside | Where-Object { [Math]::Abs($_.display - $trial.firstNew) -le $windowTolerance })
        if ($nearNew.Count -eq 1) {
            $trial.etwUniqueNearNew = [ordered]@{
                chain=$attributedChain; mode=$nearNew[0].mode; desktopVsEtwMs=($trial.firstNew - $nearNew[0].display) * $tickMs;
                inputToEtwDisplayMs=($nearNew[0].display - $trial.inputBefore) * $tickMs;
                presentToEtwDisplayMs=$nearNew[0].delay; inputToPresentMs=($nearNew[0].present - $trial.inputBefore) * $tickMs
            }
        }
    }
}
$singleRows = @($bounds | Where-Object { $_.confirmedSingleFrame -or $_.historicalSingleFrame })
$etwPairs = @($bounds | Where-Object { $null -ne $_.etwUniqueNearNew })
$lower = Stats $bounds.lowerMs -1
$upperBound = Stats $bounds.upperMs 1
$upper = Stats $bounds.upperMs
[ordered]@{
    fixturePid=[int]$fixturePids[0]; display=$displays[0]; legacySamples=$oldSchema; trials=$ExpectedTrials;
    foregroundSamples=$(if ($oldSchema) { $null } else { @($bounds | Where-Object foreground -eq '1').Count });
    inputToFirstDesktopChangeBoundsMs=[ordered]@{
        median=@($lower.median,$upperBound.median); p95=@($lower.p95,$upperBound.p95); trialIntervalWidths=(Stats $bounds.widthMs)
    };
    inputToObservedNewDesktopFrameMs=$upper;
    singleFrameSubset=[ordered]@{
        confirmed=!$oldSchema; counts=$singleRows.Count; firstNewMs=(Stats $singleRows.upperMs)
    };
    trace=[ordered]@{
        completeTimeWindow=($null -ne $etwFirst -and $etwFirst -le $begin -and $etwLast -ge [long]$samples[-1].DesktopUpdateQpc);
        rows=$events.Count; dropped=@($events | Where-Object dropped).Count; displayedWithTiming=$displayed.Count;
        chains=$chains; targetChain=$attributedChain; nonVSync=@($events | Where-Object sync -le 0).Count;
        nonUnitSync=@($events | Where-Object sync -ne 1).Count;
        presentModes=@($events | ForEach-Object mode | Sort-Object -Unique);
        presentToDisplayByMode=@($displayed | Group-Object mode | ForEach-Object { @{mode=$_.Name; ms=(Stats $_.Group.delay)} });
        trialsWithEtwCandidate=@($bounds | Where-Object etwCandidateCount -gt 0).Count; uniqueSingleFrameJoins=$etwPairs.Count;
        pairedByMode=@($etwPairs | ForEach-Object { $_.etwUniqueNearNew } | Group-Object { $_.mode } | ForEach-Object {
            @{mode=$_.Name; inputToDisplayMs=(Stats $_.Group.inputToEtwDisplayMs); inputToPresentMs=(Stats $_.Group.inputToPresentMs);
              presentToDisplayMs=(Stats $_.Group.presentToEtwDisplayMs); desktopVsEtwMs=(Stats $_.Group.desktopVsEtwMs)}
        })
    };
    samples=@($bounds)
} | ConvertTo-Json -Depth 10
