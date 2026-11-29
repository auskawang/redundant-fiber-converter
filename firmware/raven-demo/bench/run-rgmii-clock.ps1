param(
    [switch]$BuildOnly, [switch]$Frame, [switch]$SfpForward, [switch]$Iperf, [switch]$LiveTelemetry, [string]$LogPath, [switch]$Udp, [ValidateRange(1,254)][int]$PeerLastOctet = 10,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
if ($Iperf) { $SfpForward = $true }
if ($LiveTelemetry -and !$SfpForward) { throw '-LiveTelemetry requires -SfpForward.' }
if ($Udp -or $SfpForward) { $Frame = $true }
if ($Frame -and $PeerLastOctet -eq 42) { throw 'The peer must use a different IP from the STM32 at 192.168.50.42.' }
$launch = @{
    EthPower = $true
    EthSpiProbe = $true
    EthSpiReadOnly = $true
    EthSpiProof = $true
    EthSpiCoreInit = $true
    EthRgmiiClock = $true
    EthRgmiiFrame = $Frame
    EthRgmiiUdp = $Udp
    EthSfpForward = $SfpForward
    EthIperf = $Iperf
    EthSfpLive = $LiveTelemetry
    EthLiveIna = $LiveTelemetry
    EthRgmiiPeerOctet = $PeerLastOctet
    BuildOnly = $BuildOnly
    CubeIdeRoot = $CubeIdeRoot
}
& "$PSScriptRoot\..\run-handoff.ps1" @launch
if ($BuildOnly) { return }

$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
$deadline = [Diagnostics.Stopwatch]::StartNew()
do {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187460 28
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x341874[67][0-9A-Fa-f]\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex,16) }
        }
    })
    if ($words.Count -ne 7) { throw 'Unexpected RGMII SRAM log length.' }
    if ($words[0] -eq 0x52474d43 -and $words[1]) {
        'ETH1 CCIPR2=0x{0:X8} | HSIO HW_CFG=0x{1:X8} | RGMII0 CFG=0x{2:X8} | ETH1 MACCR=0x{3:X8}' -f
            $words[3], $words[4], $words[5], $words[6]
        if ($words[1] -eq 1) {
            'ETH1/DEV7 clock configuration PASS. Check PF0 GTX_CLK and PF7 RX_CLK for 125 MHz on the scope.'
            if (!$Frame) { return }
            break
        }
        $reason = @{
            2 = 'PLL4 already enabled'; 3 = 'IC12 already enabled'; 4 = 'PLL4 did not lock'
            5 = 'ETH1 clock selection did not verify'; 6 = 'ETH1 access or gates did not verify'
            7 = 'DEV7 interface mux did not verify'; 8 = 'RGMII0 clock or reset fields did not verify'
            9 = 'DEV7 MAC configuration did not verify'; 10 = 'STM32 ETH1 MAC configuration did not verify'
            11 = "Switch core setup failed with result $($words[2])"
            12 = 'Switch GPIO22 ALT1 (RGMII0 TXC) did not verify'
        }[[int]$words[1]]
        throw "RGMII clock configuration failed ($($words[1])) - $reason"
    }
    Start-Sleep -Milliseconds 200
} while ($deadline.Elapsed.TotalSeconds -lt 12)
if ($words[0] -ne 0x52474d43 -or $words[1] -ne 1) {
    $power = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187100 44
    $state = @($power | Where-Object { $_ -match '^\s*0x341871[0-9A-Fa-f]{2}\s*:' })
    throw ("No RGMII result received. Ethernet power log (magic, phase, fault, failed phase, main/load/core mV, GPIO, timers, ADC status):`n" +
           ($state -join [Environment]::NewLine))
}

'Waiting for the laptop on RJ45 port 0 to negotiate 1 Gb/s.'
$deadline.Restart()
$announced = $false
$ledAnnounced = $false
$lastIperfReport = 0
if ($LiveTelemetry) {
    . "$PSScriptRoot\sfp-telemetry-format.ps1"
    . "$PSScriptRoot\rail-telemetry-format.ps1"
    $lastInaTable = @('Waiting for board current telemetry.')
    $lastAdcTable = @('Waiting for board voltage telemetry.')
    if (!$LogPath) { $LogPath = Join-Path $PSScriptRoot ('build\sfp-live-{0}.log' -f (Get-Date -Format 'yyyyMMdd-HHmmss-fff')) }
    $lastSfpSequence = @(0,0)
    "Waiting for a complete SFP telemetry snapshot. Log file $LogPath"
}
while ($true) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187500 120
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x341875[0-7][0-9A-Fa-f]\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex,16) }
        }
    })
    if ($words.Count -ne 30 -or $words[0] -ne 0x52474d46) { throw 'Invalid RGMII frame log.' }
    if ($words[1] -eq 1) {
        if (!$announced) {
            if ($SfpForward) { 'Isolated path ready - RJ45 port 0 to SFP0, across fiber to SFP1, then DEV7.' }
            if ($Iperf) { 'STM32 iperf2 TCP server ready on 192.168.50.42:5001.' }
            else { "DEV7 and RJ45 port 0 configured. STM32 sends ARP from 192.168.50.42 to 192.168.50.$PeerLastOctet once per second." }
            $announced = $true
        }
        if ($Iperf) {
            $reportOutput = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187A40 52 -r32 0x34187A48 4
            if ($LASTEXITCODE -ne 0) { throw ($reportOutput -join [Environment]::NewLine) }
            $report = @(foreach ($line in $reportOutput) {
                if ($line -match '^\s*0x34187[Aa][0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
                    foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex,16) }
                }
            })
            if ($report.Count -eq 14) {
                if ($report[1] -eq 3) { throw 'The STM32 lwIP stack reported an assertion.' }
                if ($report[2] -ne $lastIperfReport -and $report[2] -eq $report[13] -and !($report[2] -band 1)) {
                    $lastIperfReport = $report[2]
                    'STM32 iperf report type {0} | {1} bytes in {2} ms | {3:F3} Mb/s | RX allocation drops {4} | DMA RX unavailable events {5} | RX descriptor errors {6} | TX descriptor errors {7}' -f
                        $report[3], $report[4], $report[5], ($report[6] / 1000.0), $report[7], $report[8], $words[6], $words[8]
                    'STM32 packet checks | TCP checksum/drop={0}/{1} | IPv4 checksum={2} | MAC RX CRC={3}' -f
                        $report[9], $report[10], $report[11], $report[12]
                }
            }
            Start-Sleep -Milliseconds 800
            continue
        }
        if ($LiveTelemetry) {
            $liveOutput = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187700 280 -r32 0x34187900 280 -r32 0x34187300 48 -r32 0x34187308 4 -r32 0x34187000 68 -r32 0x34187010 4
            if ($LASTEXITCODE -ne 0) { throw ($liveOutput -join [Environment]::NewLine) }
            $pair = @(foreach ($range in '7[78]','(?:79|7[Aa])') {
                ,@(foreach ($line in $liveOutput) {
                    if ($line -match ('^\s*0x3418' + $range + '[0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)')) {
                        foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex,16) }
                    }
                })
            })
            $fresh = $true
            for ($i = 0; $i -lt 2; ++$i) {
                $sample = $pair[$i]
                if ($sample.Count -ne 70 -or $sample[0] -eq 0 -or ($sample[0] -band 1) -or
                    $sample[0] -ne $sample[69] -or $sample[0] -eq $lastSfpSequence[$i]) { $fresh = $false }
            }
            if (!$fresh) { Start-Sleep -Milliseconds 250; continue }
            $timestamp = Get-Date -Format 'yyyy-MM-dd HH:mm:ss.fff'
            $traffic = "ICMP requests/replies $($words[16])/$($words[17]) | Port 0 RX/TX $($words[9])/$($words[10]) bytes | DEV7 RX/TX $($words[11])/$($words[12]) bytes"
            $snapshot = @($timestamp, $traffic)
            for ($i = 0; $i -lt 2; ++$i) {
                $lastSfpSequence[$i] = $pair[$i][0]
                $snapshot += "SFP$i"
                $snapshot += @(Show-SfpTelemetry $pair[$i] $i 1.796 3>&1 | ForEach-Object { $_.ToString() })
            }
            $rails = @(foreach ($line in $liveOutput) {
                if ($line -match '^\s*0x34187[03][0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
                    foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex,16) }
                }
            })
            if ($rails.Count -ne 31) { throw 'Unexpected board voltage/current SRAM log length.' }
            $inaTable = @(Format-InaRails ($rails[0..12]))
            $adcTable = @(Format-AdcScan ($rails[13..30]))
            if ($inaTable.Count) { $lastInaTable = $inaTable }
            if ($adcTable.Count) { $lastAdcTable = $adcTable }
            $snapshot += @('') + $lastInaTable + @('') + $lastAdcTable
            Add-Content -LiteralPath $LogPath -Value ($snapshot + '')
            Clear-Host
            'Isolated path ready - RJ45 port 0 to SFP0, across fiber to SFP1, then DEV7.'
            "Log file $LogPath"
            $snapshot
        }
        'ETH1 TX queued/done/error={0}/{1}/{2} | RX good/ARP replies/error={3}/{4}/{5} | DMA=0x{6:X8}' -f
            $words[2], $words[3], $words[8], $words[4], $words[5], $words[6], $words[7]
        'ETH1 RX queue reset/config=0x{0:X8}/0x{1:X8} | last RX error=0x{2:X8} | full-size RX={3}' -f
            $words[26],$words[27],$words[28],$words[29]
        'STM32 IPv4 192.168.50.42 | ARP replies queued={0} | ICMP echo requests/replies sent={1}/{2}' -f
            $words[15], $words[16], $words[17]
        if ($Udp) {
            'ETH1 TX queue reset/config=0x{0:X8}/0x{1:X8} | HW feature 1=0x{2:X8} | last TX error=0x{3:X8}' -f
                $words[22],$words[23],$words[24],$words[25]
            if ($words[20] -eq 1) { Write-Host 'Switch counters held during timed UDP transfer.' }
            'UDP target=10 Mb/s | completed/queued={0}/{1} datagrams | state={2}' -f $words[18],$words[19],$words[20]
            if ($words[20] -eq 2) {
                'UDP sender completed | {0:F3} Mb/s payload over {1} ms' -f ($words[18] * 1472.0 * 8 / ($words[21] * 1000)), $words[21]
                return
            }
        }
        'Switch port 0 RX/TX bytes={0}/{1} | DEV7 RX/TX bytes={2}/{3} CRC/alignment={4}' -f
            $words[9], $words[10], $words[11], $words[12], $words[13]
        if ($SfpForward) {
            $opticalOutput = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x3418765C 28
            if ($LASTEXITCODE -ne 0) { throw ($opticalOutput -join [Environment]::NewLine) }
            $octets = @(foreach ($line in $opticalOutput) {
                if ($line -match '^\s*0x341876[0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
                    foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex,16) }
                }
            })
            if ($octets.Count -eq 7) {
                if (!$ledAnnounced) {
                    if ($octets[4] -eq 1) { 'SFP LEDs - GPIO link/activity mode verified.' }
                    else { Write-Warning ('SFP LED setup failed at register 0x{0:X8}' -f $octets[0], $octets[1], $octets[2], $octets[3][4]) }
                    if ($octets[6] -eq 1) { 'RJ45 LEDs - link/activity mode verified.' }
                    else { Write-Warning ('RJ45 LED setup failed at register 0x{0:X8}' -f $octets[6]) }
                    $ledAnnounced = $true
                }
                'SFP0 / DEV5 RX/TX bytes={0}/{1} | SFP1 / DEV6 RX/TX bytes={2}/{3}' -f $octets[0], $octets[1], $octets[2], $octets[3]
            }
        }
    } elseif ($words[1]) {
        $reason = @{
            2 = 'ETH1 DMA security attributes did not verify'
            3 = 'ETH1 DMA software reset did not finish'
            4 = 'ETH1 DMA reported a fatal bus error'
            5 = 'RGMII pins, DLL or switch forwarding did not verify'
            6 = 'Switch counter-view self-test failed'
            7 = 'ETH1 transmit FIFO size unavailable or queue configuration did not verify'
            11 = 'lwIP interface or iperf2 listener failed to initialize'
            10 = 'SFP removed or cage fault detected. Cage power was shut off.'
            9 = 'Optical link did not qualify. Run the standalone SFP link test for lane diagnostics.'
            8 = 'ETH1 receive FIFO size unavailable or queue configuration did not verify'
        }[[int]$words[1]]
        if ($words[1] -eq 7) {
            'ETH1 TX queue reset/config=0x{0:X8}/0x{1:X8} | HW feature 1=0x{2:X8}' -f $words[22],$words[23],$words[24]
        }
        if ($words[1] -eq 8) {
            'ETH1 RX queue reset/config=0x{0:X8}/0x{1:X8} | HW feature 1=0x{2:X8}' -f $words[26],$words[27],$words[24]
        }
        throw ('RGMII frame test failed: {0} | DMA=0x{1:X8} | switch register=0x{2:X8}' -f $reason,$words[7],$words[14])
    } elseif ($deadline.Elapsed.TotalSeconds -gt 20) {
        throw 'RJ45 port 0 did not qualify at 1 Gb/s. Check the laptop cable and link.'
    }
    Start-Sleep -Milliseconds 800
}
