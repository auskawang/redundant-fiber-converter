param(
    [switch]$MonitorOnly,
    [switch]$PowerOnly,
    [switch]$LiveIna,
    [switch]$SpiProbe,
    [switch]$SpiReadOnly,
    [switch]$SpiProof,
    [switch]$SpiWriteProof,
    [switch]$SpiCoreInit,
    [switch]$SpiPort0,
    [switch]$SpiPort1,
    [switch]$SpiForward,
    [switch]$SpiDriverInit,
    [switch]$Once,
    [switch]$Preflight,
    [switch]$InputOnly,
    [switch]$PowerGoodInput,
    [switch]$ManualResetOnly,
    [ValidateRange(1,1000)][int]$EthClockSettleMs,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
if ($SpiForward) { $SpiPort0 = $true }
$explicitDiagnostic = $SpiProbe -or $SpiReadOnly -or $SpiProof -or $SpiWriteProof -or
    $SpiCoreInit -or $SpiPort0 -or $SpiPort1 -or $SpiDriverInit -or $Preflight -or $InputOnly -or
    $PowerGoodInput -or $ManualResetOnly
if ($PowerOnly -and ($explicitDiagnostic -or $PSBoundParameters.ContainsKey('EthClockSettleMs'))) {
    throw '-PowerOnly requires a reset-held power run.'
}
if (!$PowerOnly -and !$MonitorOnly -and !$LiveIna -and !$explicitDiagnostic -and
        !$PSBoundParameters.ContainsKey('EthClockSettleMs')) {
    $SpiPort0 = $true
}
if ($SpiPort0 -and $SpiPort1) { throw 'Select one copper PHY.' }
$watchPhy = $SpiPort0 -or $SpiPort1
if ($watchPhy) { $SpiCoreInit = $true }
if ($SpiWriteProof -or $SpiCoreInit) { $SpiProof = $true }
if ($SpiProof) { $SpiReadOnly = $true }
if ($SpiReadOnly -or $SpiDriverInit) { $SpiProbe = $true }
if ($Once -and !$MonitorOnly) { throw '-Once requires -MonitorOnly.' }
if ($MonitorOnly -and ($Preflight -or $InputOnly -or $PowerGoodInput -or $ManualResetOnly -or
        $PSBoundParameters.ContainsKey('EthClockSettleMs'))) {
    throw '-MonitorOnly cannot be combined with a launch option.'
}
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI was not found.' }

function ConvertFrom-PowerLog($Output) {
    foreach ($line in $Output) {
        if ($line -match '^\s*0x34187[01234][0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($word in ($Matches[1].Trim() -split '\s+')) {
                [Convert]::ToUInt32($word, 16)
            }
        }
    }
}

function Write-PowerStage($Record) {
    $phase, $ms, $main, $load, $core, $inputs, $fault, $failed, $adc = $Record
    $flt = [int](($inputs -band 0x0020) -ne 0)
    $pg = [int](($inputs -band 0x2000) -ne 0)
    $prefix = '[{0,4} ms]' -f $ms
    $checks = "main=$main mV, switched=$load mV, core=$core mV, FLT_N=$flt, PGOOD=$pg"
    switch ($phase) {
        19 { "$prefix PE8 manual reset asserted. FLT_N=$flt, PGOOD=$pg. Rail enables and ADC untouched." }
        18 { "$prefix PB13 digital input enabled. FLT_N=$flt, PGOOD=$pg. Rail enables and ADC untouched." }
        15 { "$prefix RAM entry, PD5 untouched. IDR=$flt (may be invalid in reset mode)." }
        16 { "$prefix PD5 pulls cleared, mode untouched. IDR=$flt (may be invalid in reset mode)." }
        17 { "$prefix PD5 digital input enabled. FLT_N=$flt. Rail enables and ADC untouched." }
        9 { "$prefix PD5 configured as input, no internal pulls. FLT_N=$flt, PGOOD=$pg" }
        10 { "$prefix PE8 manual reset asserted. FLT_N=$flt, PGOOD=$pg" }
        11 { "$prefix PB6 core enable configured low. FLT_N=$flt, PGOOD=$pg" }
        12 { "$prefix PD11 load enable configured low, before ADC setup. FLT_N=$flt, PGOOD=$pg" }
        13 { "$prefix ADC setup complete, before first rail scan. FLT_N=$flt, PGOOD=$pg" }
        14 { "$prefix Preflight complete with both enables low ($checks)." }
        1 { "$prefix Start: both enables low, manual reset asserted. Checking ADC and rail discharge." }
        2 { "$prefix PASS main 3.3 V and 160 ms off check ($checks). Enabling switched 3.3 V." }
        3 { "$prefix PASS switched 3.3 V and FLT_N ($checks). Enabling 1.15 V." }
        4 { "$prefix PASS core 1.15 V and PGOOD ($checks). Both rails qualified; reset held." }
        5 { "$prefix PASS core 1.15 V and PGOOD ($checks). Holding reset through the configured clock-startup bound and reset guard." }
        6 { "$prefix Clock wait elapsed ($checks). Releasing PE8 to high impedance; allowing 285 ms for the MIC2774." }
        7 { "$prefix Supervisor wait elapsed ($checks). Verify actual LAN nRESET on the scope, then check switch readiness." }
        8 {
            $reason = @{
                1 = 'CPU clock is not HSI'
                2 = 'ADC setup or conversion failed'
                3 = 'Main 3.3 V or rail discharge did not qualify'
                4 = 'Load switch FLT_N asserted'
                5 = 'Switched 3.3 V qualification timed out'
                6 = 'Core ADC voltage or PGOOD qualification timed out'
                7 = 'Main 3.3 V out of range'
                8 = 'Switched 3.3 V out of range'
                9 = 'Core voltage out of range or PGOOD dropped'
                10 = 'Core voltage reached the 1300 mV overvoltage trip'
            }[[int]$fault]
            "$prefix FAIL in stage $failed ($reason). $checks. ADC status $('0x{0:X}' -f $adc). Reset asserted, enables off."
        }
    }
}

function Read-PowerLog {
    $inaReads = @()
    if ($LiveIna) {
        $inaReads = @('-r32','0x34187300','48','-r32','0x34187308','4',
                      '-r32','0x34187000','68','-r32','0x34187010','4')
    }
    $spiReads = @()
    if ($SpiProbe) {
        $spiBytes = if ($SpiForward) { '260' } else { '200' }
        $spiReads = @('-r32','0x34187340',$spiBytes)
    }
    if ($watchPhy) { $spiReads += @('-r32','0x341873CC','4') }
    if ($SpiForward) { $spiReads += @('-r32','0x341873E4','4') }
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187100 336 @inaReads @spiReads
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(ConvertFrom-PowerLog $output)
    $expected = if ($LiveIna) { 115 } else { 84 }
    if ($SpiProbe) { $expected += 50 }
    if ($watchPhy) { $expected++ }
    if ($SpiForward) { $expected += 16 }
    if ($words.Count -ne $expected) { throw 'Unexpected SWD log length.' }
    $words
}

. "$PSScriptRoot\rail-telemetry-format.ps1"

function Format-LivePower($Words) {
    $state = @{4 = 'Reset held'; 7 = 'Reset release commanded'}[[int]$Words[1]]
    $flt = [int](($Words[7] -band 0x0020) -ne 0)
    $pg = [int](($Words[7] -band 0x2000) -ne 0)
    $line = '{0:HH:mm:ss}  {1} | Main 3.3 V {2:F3} V | Switch 3.3 V {3:F3} V | Core {4:F3} V | FLT_N={5} | PGOOD={6}' -f
        (Get-Date), $state, ($Words[4] / 1000), ($Words[5] / 1000), ($Words[6] / 1000), $flt, $pg
    $line
}


function Format-SpiProbe($Words) {
    $offset = if ($LiveIna) { 115 } else { 84 }
    if ($Words[$offset] -ne 0x53504934) { return 'SPI4 probe telemetry unavailable in this image' }
    $result = $Words[$offset + 1]
    if ($result -ge 12 -and $result -le 24) {
        $verdict = if ($result -ne 13) { 'PASS' } else { 'FAIL' }
        $id = $Words[$offset + 20]
        'SPI4 proof {0} | IF_CFGSTAT=0x{1:X8}, 0x{2:X8}' -f $verdict,$Words[$offset + 2],$Words[$offset + 3]
        if ($Words[$offset + 2] -eq 15 -and $Words[$offset + 3] -eq 15) {
            'CHIP_ID=0x{0:X8}, 0x{1:X8} | PARTID=0x{2:X4} (expected 0x6455) | REV={3} | ONE={4}' -f
                $id,$Words[$offset + 21],(($id -shr 12) -band 0xffff),($id -shr 28),($id -band 1)
            'BUILDID candidate (0x4018): 0x{0:X8}' -f $Words[$offset + 22]
        }
        if ($result -in 14,15) {
            $steps = $Words[$offset + 25]
            $changed = if ($steps -band 2) { '0x{0:X8}' -f $Words[$offset + 23] } else { 'unavailable' }
            $restored = if ($steps -band 8) { '0x{0:X8}' -f $Words[$offset + 24] } else { 'unavailable' }
            $writeVerdict = if ($result -eq 14) { 'PASS' } else { 'FAIL' }
            "SPI4 write proof $writeVerdict | set 2, read $changed | restore 15, read $restored"
        } elseif ($SpiWriteProof) {
            'SPI4 padding write skipped because the identity or status check failed.'
        }
        if ($result -ge 16) {
            $coreMessage = @{
                16 = 'PASS: RAM initialization complete and CORE_ENA read back high'
                17 = 'FAIL: initial RESET_CFG read'
                18 = 'SKIP: CORE_ENA was already high; RAM initialization was not attempted'
                19 = 'FAIL: initial RAM_INIT read or RAM already busy'
                20 = 'FAIL: RAM_INIT write transfer'
                21 = 'FAIL: RAM_INIT poll transfer or invalid read'
                22 = 'FAIL: RAM_INIT stayed busy'
                23 = 'FAIL: CORE_ENA write/readback'
                24 = 'FAIL: chip soft reset did not complete with valid SPI status and identity'
            }[[int]$result]
            'Switch core {0}' -f $coreMessage
            'RESET_CFG initial=0x{0:X8} | RAM_INIT last=0x{1:X8} | RESET_CFG final=0x{2:X8} | poll count={3}' -f
                $Words[$offset + 26],$Words[$offset + 27],$Words[$offset + 28],$Words[$offset + 29]
        } elseif ($SpiCoreInit) {
            'Switch core initialization skipped because the identity or status check failed.'
        }
        return
    }
    if ($result -in 8,9,10) {
        $bytes = @(for ($i = 0; $i -lt 22; ++$i) {
            $word = $Words[$offset + 14 + [int][Math]::Floor($i / 4)]
            '{0:X2}' -f (($word -shr (8 * ($i % 4))) -band 0xff)
        })
        $label = @{8='read-only';9='driver init PASS';10='driver init FAIL'}[[int]$result]
        'SPI4 {0} | IF_CFGSTAT 0x4020 | STM32 SPI_SR 0x{1:X8}' -f $label,$Words[$offset + 4]
        'MISO [00..21]: ' + ($bytes -join ' ')
        'Payload [18..21]: 0x{0:X8}' -f $Words[$offset + 2]
        if ($result -in 9,10) {
            'Padding={0} | IF_STAT={1}' -f ($Words[$offset + 2] -band 15), (($Words[$offset + 2] -shr 16) -band 1)
        }
        return
    }
    $message = @{
        0 = 'probe pending'
        1 = 'PASS IF_CFGSTAT'
        2 = 'FAIL IF_CTRL write transfer'
        3 = 'FAIL IF_CFGSTAT read transfer'
        4 = 'FAIL unexpected IF_CFGSTAT'
        5 = 'FAIL SPI4 secure attribution'
        6 = 'FAIL SPI4 clock gate or kernel source'
        7 = 'FAIL SPI4 configuration readback'
        11 = 'FAIL IF_CFGSTAT write transfer'
    }[[int]$result]
    'SPI4 {0} | reads 0x{1:X8}, 0x{2:X8} | STM32 SPI_SR 0x{3:X8}' -f
        $message, $Words[$offset + 2], $Words[$offset + 3], $Words[$offset + 4]
    switch ($Words[$offset + 12]) {
        1 { 'SPI4 IF_CFGSTAT with weak PE13 pulldown: 0x{0:X8}' -f $Words[$offset + 13] }
        2 { 'SPI4 IF_CFGSTAT with weak PE13 pulldown: transfer failed' }
    }
    if ($result -in 2,3,5,6,7,11) {
        'SPI4 registers | RIF_SEC=0x{0:X8} APB2ENR=0x{1:X8} CCIPR9=0x{2:X8} CFG1=0x{3:X8} CFG2=0x{4:X8} CR1=0x{5:X8} wait-mask=0x{6:X8}' -f
            $Words[($offset + 5)..($offset + 11)]
    }
}

function Format-CopperPhy($Words) {
    $offset = if ($LiveIna) { 115 } else { 84 }
    'CuPHY reset | CUPHY_COMMON_CFG initial=0x{0:X8}, final=0x{1:X8}' -f $Words[$offset + 36],$Words[$offset + 37]
    $phy = $Words[$offset + 38]
    $expectedPhy = if ($SpiPort1) { 2 } else { 1 }
    if ($phy -and $phy -ne $expectedPhy) { return "Running diagnostic is for PHY $phy. Select the matching monitor option." }
    $port = $expectedPhy - 1
    $sequence = $Words[$offset + 35]
    if (!$sequence -or ($sequence -band 1) -or $sequence -ne $Words[$offset + 50]) {
        return "Port $port PHY sample pending"
    }
    $result = $Words[$offset + 30]
    $id = $Words[$offset + 31]
    $status = $Words[$offset + 32]
    if ($result -ne 1) {
        $reason = @{2='PHY ID read failed';3='invalid PHY ID';4='BMSR read failed';5='shared CuPHY reset release failed'}[[int]$result]
        return ('Port {0} PHY {1} {2} | PHY_ID=0x{3:X8} | MIIM_STATUS=0x{4:X8} | MIIM_DATA=0x{5:X8}' -f
            $port,$expectedPhy,$reason,$id,$Words[$offset + 33],$Words[$offset + 34])
    }
    $link = if ($status -band 4) { 'UP' } else { 'DOWN' }
    $an = if ($status -band 32) { 'complete' } else { 'incomplete' }
    'Port {0} PHY {1} | PHY_ID=0x{2:X8} | BMSR=0x{3:X4},0x{4:X4} | Link {5} | Auto-negotiation {6}' -f
        $port,$expectedPhy,$id,($status -shr 16),($status -band 0xffff),$link,$an
}

function Watch-Power {
    $firstFrame = $true
    $lastIna = @()
    $lastAdc = @()
    $lastCounters = @()
    $lastPhy = @()
    $inaSequence = 0
    do {
        $words = @(Read-PowerLog)
        if ($words[0] -ne 0x45544850) { throw 'No Ethernet power-sequence log found in SRAM.' }
        if ($words[1] -eq 8) {
            $count = $words[11]
            if ($count -ge 1 -and $count -le 8) {
                $start = 12 + 9 * ($count - 1)
                if ($words[$start] -eq 8) {
                    Write-PowerStage ($words[$start..($start + 8)])
                    return
                }
            }
            throw ('Ethernet sequence fault {0} in stage {1}.' -f $words[2], $words[3])
        }
        if ($words[1] -notin 4,7) {
            throw "The Ethernet power sequence has not reached a monitored steady state (stage $($words[1]))."
        }
        if ($LiveIna -and !$Once -and !$firstFrame) { Clear-Host }
        Format-LivePower $words
        if ($SpiProbe) { Format-SpiProbe $words }
        if ($watchPhy) {
            $phy = @(Format-CopperPhy $words)
            if (($phy -join ' ') -notmatch 'sample pending') { $lastPhy = $phy }
            $lastPhy
        }
        if ($SpiForward) {
            $offset = if ($LiveIna) { 115 } else { 84 }
            switch ($words[$offset + 39]) {
                0 { 'Forwarding: waiting for the first PHY sample' }
                1 { 'Forwarding: waiting for both copper links and auto-negotiation' }
                2 { 'Forwarding: both ends must advertise 1000BASE-T full duplex for this test' }
                3 {
                    if ($words[$offset + 63] -ne 0x564c414e) {
                        'Forwarding telemetry requires the updated -SpiForward RAM image'
                        break
                    }
                    'MAC statistics self-test PASS: separate RX octet counters verified and restored'
                    'Configuration verified | VLAN {0} untagged | members=0x{1:X3} flood=0x{2:X3} | source masks 0->1, 1->0' -f
                        ($words[$offset + 54] -band 0xfff),($words[$offset + 55] -band 0x3ff),($words[$offset + 56] -band 0x3ff)
                    for ($port = 0; $port -lt 2; ++$port) {
                        $start = $offset + 57 + 3 * $port
                        'Port {0} | negotiated 1 Gb/s full duplex at setup | DEV_CLOCK=0x{1:X8} MAC_EN=0x{2:X8} QSYS_MODE=0x{3:X8}' -f
                            $port,$words[$start],$words[$start + 1],$words[$start + 2]
                    }
                    $ledStatus = $words[$offset + 64]
                    if ($ledStatus -eq 1) {
                        'RJ45 LED configuration verified on ports 0 and 1'
                    } elseif ($ledStatus) {
                        'RJ45 LED configuration failed at register 0x{0:X8}' -f $ledStatus
                    }
                    $seq = $words[$offset + 41]
                    if ($seq -eq 2147483648) {
                        'MAC counter read failed'
                    } elseif ($seq -and !($seq -band 1) -and $seq -eq $words[$offset + 66]) {
                        $lastCounters = @(for ($port = 0; $port -lt 2; ++$port) {
                            $start = $offset + 42 + 6 * $port
                            'Port {0} | RX bytes={1} RX broadcast={2} | TX bytes={3} TX broadcast={4} | RX CRC/alignment={5} RX symbol={6}' -f
                                $port,$words[$start],$words[$start + 1],$words[$start + 2],$words[$start + 3],$words[$start + 4],$words[$start + 5]
                        })
                    }
                    $lastCounters
                }
                5 { 'MAC statistics self-test FAIL: port selection, counter readback or restore did not verify' }
                4 {
                    $address = $words[$offset + 40]
                    'Forwarding FAIL: register 0x{0:X8} did not verify' -f $address
                    if ($address -in @(0x145CBC, 0x145CC0, 0x145CC4)) {
                        $phase = @{
                            1 = 'initialize table'; 2 = 'set write operands'; 3 = 'commit entry'
                            4 = 'issue table read'; 5 = 'verify VID and flags'; 6 = 'verify membership'
                        }[[int]$words[$offset + 62]]
                        'VLAN stage: {0} | index/flags=0x{1:X8} members=0x{2:X8}' -f
                            $phase,$words[$offset + 54],$words[$offset + 55]
                    }
                }
            }
        }
        if ($LiveIna) {
            if ($words[85] -or $words[84] -ne 0x494e4134 -or $words[86] -ne $inaSequence) {
                $ina = @(Format-InaRails ($words[84..96]))
                if ($ina.Count) {
                    if ($ina.Count -gt 1) {
                        $lastIna = $ina
                        $inaSequence = $words[86]
                    } else {
                        $ina
                    }
                }
            }
            $lastIna
            $adc = @(Format-AdcScan ($words[97..114]))
            if ($adc.Count -gt 1) { $lastAdc = $adc } else { $adc }
            $lastAdc
        }
        $firstFrame = $false
        if (!$Once) { Start-Sleep -Milliseconds 500 }
    } until ($Once)
}

if ($MonitorOnly) {
    Watch-Power
    return
}

$launch = @{
    EthPower = $true
    EthLiveIna = $LiveIna
    EthSpiProbe = $SpiProbe
    EthSpiReadOnly = $SpiReadOnly
    EthSpiProof = $SpiProof
    EthSpiWriteProof = $SpiWriteProof
    EthSpiCoreInit = $SpiCoreInit
    EthSpiPort0 = $SpiPort0
    EthSpiPort1 = $SpiPort1
    EthSpiForward = $SpiForward
    EthSpiDriverInit = $SpiDriverInit
    EthPreflight = $Preflight
    EthInputOnly = ($InputOnly -or $PowerGoodInput -or $ManualResetOnly)
    EthPowerGoodInput = ($PowerGoodInput -or $ManualResetOnly)
    EthManualReset = $ManualResetOnly
    CubeIdeRoot = $CubeIdeRoot
}
if ($PSBoundParameters.ContainsKey('EthClockSettleMs')) {
    $launch.EthClockSettleMs = $EthClockSettleMs
}
Write-Host 'Starting the Ethernet switch sequence from SRAM. Stage times come from the STM32.'
& "$PSScriptRoot\..\run-handoff.ps1" @launch

$printed = 0
$deadline = [Diagnostics.Stopwatch]::StartNew()
while ($deadline.Elapsed.TotalSeconds -lt 15) {
    $words = @(Read-PowerLog)
    if ($words[0] -eq 0x45544850) {
        $count = $words[11]
        if ($count -gt 8) { throw 'Invalid STM32 log count.' }
        while ($printed -lt $count) {
            $start = 12 + 9 * $printed
            $record = $words[$start..($start + 8)]
            Write-PowerStage $record
            $printed++
            if ($record[0] -eq 8) { throw 'The STM32 latched a power-sequence fault.' }
        }
        $complete = if ($ManualResetOnly) { @(19) } elseif ($PowerGoodInput) { @(18) } else { @(4,7,14,17) }
        if ($printed -gt 0 -and $record[0] -in $complete) {
            if ($SpiProbe) { Format-SpiProbe $words }
            $spiOffset = if ($LiveIna) { 115 } else { 84 }
            if ($watchPhy -and $words[$spiOffset + 1] -eq 16) {
                Watch-Power
            } elseif ($LiveIna) {
                Watch-Power
            }
            return
        }
    }
    Start-Sleep -Milliseconds 100
}
throw 'Timed out waiting for a completed power sequence in SRAM.'
