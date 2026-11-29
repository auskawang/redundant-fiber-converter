param(
    [string]$Destination = '192.168.50.11',
    [ValidateRange(5,600)][int]$DurationSeconds = 45,
    [ValidateRange(10,1000)][int]$IntervalMs = 20,
    [ValidateRange(20,2000)][int]$TimeoutMs = 100
)
$ErrorActionPreference = 'Stop'
$route = Find-NetRoute -RemoteIPAddress $Destination |
    Where-Object { $_.PSObject.Properties['IPAddress'] } | Select-Object -First 1
if ($route.IPAddress -ne '192.168.50.10') {
    throw "Windows selected source '$($route.IPAddress)'. Run on Laptop A with the RAVEN adapter configured as 192.168.50.10."
}

$ping = [System.Net.NetworkInformation.Ping]::new()
$clock = [Diagnostics.Stopwatch]::StartNew()
$lastGood = $null
$firstMiss = $null
$missed = 0
$successes = 0
$recoveries = 0
$logPath = Join-Path (Get-Location) ('raven-failover-{0:yyyyMMdd-HHmmss-fff}.csv' -f (Get-Date))
$writer = [IO.StreamWriter]::new($logPath, $false)
try {
    $writer.WriteLine('send_ms,complete_ms,status,rtt_ms')
    "Probing $Destination from $($route.IPAddress) for $DurationSeconds seconds."
    "Wait for the baseline reply, then unplug SFP0. Log $logPath"
    while ($clock.Elapsed.TotalSeconds -lt $DurationSeconds) {
        $start = $clock.Elapsed.TotalMilliseconds
        $reply = $ping.Send($Destination, $TimeoutMs)
        $end = $clock.Elapsed.TotalMilliseconds
        $rtt = if ($reply.Status -eq 'Success') { $reply.RoundtripTime } else { '' }
        $writer.WriteLine([string]::Format([Globalization.CultureInfo]::InvariantCulture,
            '{0:F3},{1:F3},{2},{3}', $start, $end, $reply.Status, $rtt))
        if ($reply.Status -eq 'Success') {
            ++$successes
            if ($null -eq $lastGood) { 'Baseline reply received.' }
            elseif ($null -ne $firstMiss) {
                ++$recoveries
                'Recovered after {0} failed probes | gap between successful replies {1:F1} ms | first failed send to recovery reply {2:F1} ms' -f
                    $missed, ($end - $lastGood), ($end - $firstMiss)
            }
            $lastGood = $end
            $firstMiss = $null
            $missed = 0
        } elseif ($null -ne $lastGood) {
            if ($null -eq $firstMiss) {
                $firstMiss = $start
                'First failed probe at {0:F1} ms ({1})' -f $start, $reply.Status
            }
            ++$missed
        }
        $sleep = $IntervalMs - [int]($clock.Elapsed.TotalMilliseconds - $start)
        if ($sleep -gt 0) { Start-Sleep -Milliseconds $sleep }
    }
    "Successful replies $successes | observed recoveries $recoveries"
    if ($missed) { "Run ended during a loss burst ($missed failed probes)." }
} finally {
    $writer.Dispose()
    $ping.Dispose()
}