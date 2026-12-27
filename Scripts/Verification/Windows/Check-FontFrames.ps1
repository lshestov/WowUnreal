param([Parameter(Mandatory)][string]$Path, [switch]$ReportOnly)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
function Get-GlyphMask([Drawing.Bitmap]$Shot, [int]$Row) {
    $mask=[System.Collections.Generic.HashSet[int]]::new()
    $start=280+53*$Row
    $top=330
    for($y=$start; $y -lt $start+49; ++$y) {
        for($x=402; $x -lt 900; ++$x) {
            if ($Shot.GetPixel($x,$y).R -gt 120) {
                [void]$mask.Add(($y-$start)*1024+$x)
                if($y-$start -lt $top){$top=$y-$start}
            }
        }
    }
    if ($mask.Count -lt 1200) {throw "Missing font data in row $Row"}
    $out=[System.Collections.Generic.HashSet[int]]::new()
    foreach($pixel in $mask){[void]$out.Add($pixel - ($top*1024))}
    return ,$out
}
function Measure-Shape($Mask,$Other) {
    $best=0
    foreach($dy in -1,0,1){foreach($dx in -1,0,1){
        $n=0
        foreach($pixel in $Mask){if($Other.Contains($pixel+$dx+$dy*1024)){$n++}}
        $best=[math]::Max($n,$best)
    }}
    return [math]::Round((2*$best)/($Mask.Count+$Other.Count),4)
}
$rows = foreach ($profile in 'a','b'){
    foreach($capture in '01-before','02-after'){
        $shot=[Drawing.Bitmap]::new((Resolve-Path -LiteralPath (Join-Path $Path "$profile/$capture.png")).Path)
        try {
            if($shot.Width -ne 1280 -or $shot.Height -ne 900){throw 'Expected 1280x900'}
            $override=Get-GlyphMask $shot 0
            $expected=if($profile -eq 'b'){'Morpheus'}elseif($capture -eq '01-before'){'Arial'}else{'Skurri'}
            $scores=[ordered]@{}
            $r=0
            foreach($face in 'Arial','Morpheus','Skurri'){$r++;$scores[$face]=Measure-Shape $override (Get-GlyphMask $shot $r)}
            [pscustomobject]@{Profile=$profile;Capture=$capture;Expected=$expected;Arial=$scores.Arial;Morpheus=$scores.Morpheus;Skurri=$scores.Skurri;Passed=($scores[$expected] -gt 0.9 -and @($scores.Values | Where-Object {$_ -gt .75}).Count -eq 1)}
        }finally{$shot.Dispose()}
    }
}
$rows|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $Path 'font-shapes.json')
$rows | Format-Table
if(!$ReportOnly -and ($rows.Passed -contains $false)){throw 'Rendered font differs from intended reference'}
