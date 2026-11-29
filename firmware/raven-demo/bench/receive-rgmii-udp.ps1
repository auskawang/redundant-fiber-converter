param(
    [string]$LocalAddress = '192.168.50.10',
    [string]$SourceAddress = '192.168.50.42'
)

$ErrorActionPreference = 'Stop'
$endpoint = [Net.IPEndPoint]::new([Net.IPAddress]::Parse($LocalAddress), 5001)
$socket = [Net.Sockets.UdpClient]::new($endpoint)
try {
    $socket.Client.ReceiveBufferSize = 1048576
    $socket.Client.ReceiveTimeout = 120000
    $peer = [Net.IPEndPoint]::new([Net.IPAddress]::Any, 0)
    $seen = [Collections.Generic.HashSet[uint32]]::new()
    $clock = [Diagnostics.Stopwatch]::new()
    $lastPacketMs = 0
    $nextReportMs = 1000
    $rejected = 0
    $highest = -1
    Write-Host "Waiting for RAVEN UDP on $LocalAddress port 5001."
    while ($true) {
        try {
            $packet = $socket.Receive([ref]$peer)
        } catch {
            $cause = $_.Exception.GetBaseException()
            if ($cause -isnot [Net.Sockets.SocketException] -or
                $cause.SocketErrorCode -ne [Net.Sockets.SocketError]::TimedOut) { throw }
            if (!$seen.Count) { throw "No matching RAVEN UDP from $SourceAddress arrived. Rejected datagrams: $rejected." }
            break
        }
        if ($peer.Address.IPAddressToString -ne $SourceAddress -or $peer.Port -ne 5001 -or
            $packet.Length -ne 1472 -or [BitConverter]::ToUInt32($packet,0) -ne 0x31555652) {
            ++$rejected
            if ($rejected -eq 1) {
                Write-Host "First rejected UDP packet: $peer, $($packet.Length) bytes."
            }
            continue
        }
        if (!$clock.IsRunning) {
            $clock.Start()
            $socket.Client.ReceiveTimeout = 2000
        }
        $sequence = [uint32](([uint32]$packet[4] -shl 24) -bor ([uint32]$packet[5] -shl 16) -bor
            ([uint32]$packet[6] -shl 8) -bor [uint32]$packet[7])
        if ($seen.Add($sequence)) {
            $highest = [Math]::Max([long]$highest, [long]$sequence)
            $lastPacketMs = $clock.Elapsed.TotalMilliseconds
            if ($seen.Count -eq 1 -or $lastPacketMs -ge $nextReportMs) {
                Write-Host "Receiving: $($seen.Count) datagrams, $rejected rejected."
                $nextReportMs = $lastPacketMs + 1000
            }
        }
    }

    $expected = $highest + 1
    $bytes = $seen.Count * 1472
    'UDP receiver | {0} unique datagrams | {1} payload bytes | {2} missing through sequence {3}' -f
        $seen.Count,$bytes,($expected - $seen.Count),$highest
    'Payload rate over the 10 s test window: {0:F3} Mb/s | First to last packet: {1:F0} ms' -f
        ($bytes * 8 / 10000000.0),$lastPacketMs
} finally {
    $socket.Dispose()
}
