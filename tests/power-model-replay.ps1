param([Parameter(Mandatory=$true)][string]$CsvPath)
$ErrorActionPreference = 'Stop'
$culture = [Globalization.CultureInfo]::InvariantCulture
$samples = @(Import-Csv -LiteralPath $CsvPath | Where-Object { $_.fusion_internal_w -ne '' } | ForEach-Object {
    $watts = [double]::Parse($_.fusion_internal_w, $culture) * 1.02255 + 24.38
    if ([double]::IsNaN($watts) -or [double]::IsInfinity($watts) -or $watts -le 1) {
        throw 'Invalid replay power'
    }
    [pscustomobject]@{Ms=[long]::Parse($_.elapsed_ms, $culture); Watts=$watts}
})
if ($samples.Count -lt 2) { throw 'At least two valid samples are required' }

# Response diagnostics only: raw software power is NOT an outlet-meter ground truth.
foreach ($interval in @(250, 2000)) {
    $previous = $samples[0].Ms
    $old = $samples[0].Watts
    $current = $old
    $oldGap = 0.0
    $newGap = 0.0
    $count = 0
    foreach ($sample in $samples | Select-Object -Skip 1) {
        if ($sample.Ms -lt $previous) { throw 'Out-of-order replay timestamp' }
        $elapsed = $sample.Ms - $previous
        if ($elapsed -lt $interval) { continue }
        $dt = $elapsed / 1000.0
        $oldAlpha = [Math]::Min(1.0, [Math]::Max(0.05, $dt / 5.0))
        $oldDelta = [Math]::Abs($sample.Watts - $old)
        if ($oldDelta -ge 22) { $oldAlpha=[Math]::Max($oldAlpha,0.70) }
        elseif ($oldDelta -ge 12) { $oldAlpha=[Math]::Max($oldAlpha,0.10) }
        $old += ($sample.Watts - $old) * $oldAlpha
        $referenceAlpha = 0.05
        $delta = [Math]::Abs($sample.Watts - $current)
        if ($delta -ge 22) { $referenceAlpha=0.70 }
        elseif ($delta -ge 12) { $referenceAlpha=0.10 }
        $alpha = 1.0 - [Math]::Pow(1.0 - $referenceAlpha, $dt / 0.25)
        $before = $current
        $current = if ($elapsed -gt 15000) { $sample.Watts } else {
            $current + ($sample.Watts - $current) * $alpha
        }
        if ($current -lt [Math]::Min($before,$sample.Watts)-0.001 -or
            $current -gt [Math]::Max($before,$sample.Watts)+0.001) { throw 'Filter overshoot' }
        $oldGap += [Math]::Abs($old-$sample.Watts)
        $newGap += [Math]::Abs($current-$sample.Watts)
        $count++
        $previous=$sample.Ms
    }
    if ($count -eq 0) { throw 'No replay updates' }
    [pscustomobject]@{
        IntervalMs=$interval; InputSamples=$samples.Count; Updates=$count
        OldMeanGapToRawW=[Math]::Round($oldGap/$count,3)
        NewMeanGapToRawW=[Math]::Round($newGap/$count,3)
        Overshoots=0; MeterAccuracy='Not evaluated: no meter ground truth in CSV'
    }
}
