param([switch]$BuildOnly, [ValidateSet(-1,0,1)][int]$SfpCage = -1, [switch]$SfpTelemetry, [switch]$SfpPowerProbe, [switch]$EthPower, [switch]$EthPreflight, [switch]$EthLoadPulse, [switch]$EthLiveIna, [switch]$EthSpiProbe, [switch]$EthSpiReadOnly, [switch]$EthSpiProof, [switch]$EthSpiWriteProof, [switch]$EthSpiCoreInit, [switch]$EthSpiPort0, [switch]$EthSpiPort1, [switch]$EthSpiForward, [switch]$EthSfpLink, [switch]$Sfp1Peer, [switch]$RavenStage2, [switch]$RavenStandalone, [switch]$RavenOpticalFailover, [switch]$RavenFrerProbe, [switch]$RavenFrerClassifier, [switch]$RavenFrerTrial, [switch]$RavenFrerWarning, [switch]$RavenTelemetry, [switch]$RavenFrerScripted, [switch]$RavenRj45Port1, [switch]$RavenRj45Auto, [switch]$RavenReceiverLed, [switch]$RavenFrerAnyMac, [switch]$EthSfpLoopback, [switch]$EthSfpForward, [ValidateSet(0,1,2)][int]$RavenBridge = 0, [switch]$EthSfpLive, [switch]$EthRgmiiClock, [switch]$EthRgmiiFrame, [switch]$EthRgmiiUdp, [switch]$EthIperf, [ValidateRange(1,254)][int]$EthRgmiiPeerOctet = 10, [switch]$EthSpiDriverInit, [switch]$EthInputOnly, [switch]$EthPowerGoodInput, [switch]$EthManualReset, [ValidateRange(1,1000)][int]$EthClockSettleMs = 10, [switch]$FromNor, [switch]$EthernetNorLoader, [switch]$Adc, [switch]$Adc2, [switch]$Sense1V8, [switch]$Sense1V15, [switch]$AdcScan, [switch]$InaDiag, [switch]$BoardDiag, [switch]$Sfp0SwitchTest, [switch]$Sfp1SwitchTest, [switch]$AdcExternalOnly, [switch]$AdcSkipCalibration, [switch]$AdcBandgap, [switch]$AdcNoPcsel, [ValidateSet(1,2,4,8)][int]$AdcClockDiv = 8, [ValidateRange(0,7)][int]$AdcSampleCode = 7, [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

if ($RavenTelemetry -and !$RavenFrerWarning) { throw "-RavenTelemetry requires -RavenFrerWarning." }
$ErrorActionPreference = 'Stop'
if ($RavenReceiverLed -and !$RavenFrerScripted) { throw "-RavenReceiverLed requires the scripted SRAM build." }
if ($RavenRj45Auto -and (!$RavenStage2 -or $RavenRj45Port1)) { throw "-RavenRj45Auto requires Stage 2 and cannot be combined with -RavenRj45Port1." }
if ($RavenRj45Port1 -and !$RavenStage2) { throw "-RavenRj45Port1 requires -RavenStage2." }
if ($RavenFrerScripted -and !$RavenFrerWarning) { throw "-RavenFrerScripted requires -RavenFrerWarning." }
if ($RavenFrerWarning -and (!$RavenFrerTrial -or !$RavenOpticalFailover -or $FromNor)) { throw '-RavenFrerWarning requires the SRAM FRER trial and -RavenOpticalFailover.' }
if ($RavenFrerTrial -and (!$RavenFrerProbe -or $RavenFrerClassifier -or $RavenFrerAnyMac -or ($RavenOpticalFailover -and !$RavenFrerWarning))) { throw 'FRER trial requires -RavenFrerProbe and uses its own classifier and forwarding.' }
if ($RavenFrerClassifier -and (!$RavenFrerProbe -or $RavenBridge -ne 1)) { throw 'Use -RavenFrerClassifier with the RAVEN1 FRER probe.' }
if ($RavenFrerProbe -and !$RavenStandalone) { throw '-RavenFrerProbe requires -RavenStandalone.' }
if ($RavenOpticalFailover -and !$RavenStandalone) { throw '-RavenOpticalFailover requires -RavenStandalone.' }
if ($RavenStandalone -and !$RavenStage2) { throw '-RavenStandalone requires -RavenStage2.' }
if ($RavenStage2 -and (!$RavenBridge -or $Sfp1Peer)) { throw 'Stage 2 requires -RavenBridge 1 or 2.' }
if ($Sfp1Peer) {
    if ($FromNor -or $RavenBridge -or $EthRgmiiClock -or $EthLiveIna -or $EthSfpLoopback) {
        throw 'Select the standalone SFP1 peer test.'
    }
    $EthPower = $EthSpiProbe = $EthSpiReadOnly = $EthSpiProof = $EthSpiCoreInit = $EthSfpLink = $true
}
if ($RavenBridge) {
    if ($FromNor -or $EthIperf -or $EthSfpLive -or $EthRgmiiUdp -or $EthLiveIna) {
        throw 'Select one standalone bridge image.'
    }
    $EthPower = $EthSpiProbe = $EthSpiReadOnly = $EthSpiProof = $EthSpiCoreInit = $true
    $EthRgmiiClock = $EthRgmiiFrame = $EthSfpForward = $true
    $EthRgmiiPeerOctet = 9 + $RavenBridge
}
if ($EthernetNorLoader -and !$FromNor) { throw '-EthernetNorLoader requires -FromNor.' }
if ($EthIperf -and (!$EthSfpForward -or $EthSfpLive -or $EthLiveIna -or $EthRgmiiUdp -or $FromNor)) {
    throw 'The iperf2 image requires standalone SRAM SFP forwarding.'
}
if ($EthSfpLive -and !$EthSfpForward) { throw 'Live SFP telemetry requires SFP forwarding.' }
if ($EthSfpForward -and (!$EthRgmiiFrame -or $EthRgmiiUdp)) { throw '-EthSfpForward requires the RGMII frame test without UDP.' }
if ($EthSfpLoopback -and $EthSfpForward) { throw 'Select the standalone SFP loopback or forwarding test.' }
if ($EthSfpForward -or $EthSfpLoopback) { $EthSfpLink = $true }
if ($EthSfpLink -and (!$EthSpiCoreInit -or ($EthRgmiiClock -and !$EthSfpForward) -or $EthSpiPort0 -or $EthSpiPort1 -or $EthSpiForward -or $EthPreflight -or $EthInputOnly -or $EthLoadPulse)) {
    throw '-EthSfpLink requires the Ethernet switch core diagnostic by itself.'
}
if ($EthRgmiiClock -and (!$EthSpiCoreInit -or $EthSpiPort0 -or $EthSpiPort1 -or $EthSpiForward -or $EthernetNorLoader)) {
    throw '-EthRgmiiClock requires the Ethernet switch core diagnostic by itself.'
}
if ($EthRgmiiUdp -and !$EthRgmiiFrame) { throw 'UDP throughput requires the RGMII frame diagnostic.' }
if ($EthRgmiiFrame -and !$EthRgmiiClock) { throw '-EthRgmiiFrame requires -EthRgmiiClock.' }
if ($EthSpiForward -and (!$EthSpiPort0 -or $EthSpiPort1)) { throw '-EthSpiForward requires the port 0 diagnostic.' }
if ($EthSpiPort0 -and $EthSpiPort1) { throw 'Select one copper PHY.' }
if ($EthSpiPort1) { $EthSpiPort0 = $true }
if ($EthSpiPort0 -and !$EthSpiCoreInit) { throw '-EthSpiPort0 requires -EthSpiCoreInit.' }
if ($EthSpiCoreInit -and (!$EthSpiProof -or $EthSpiWriteProof)) {
    throw '-EthSpiCoreInit requires -EthSpiProof without the padding-write test.'
}
if ($EthSpiWriteProof -and !$EthSpiProof) { throw '-EthSpiWriteProof requires -EthSpiProof.' }
if ($EthSpiProof -and !$EthSpiReadOnly) { throw '-EthSpiProof requires -EthSpiReadOnly.' }
if (($EthSpiReadOnly -or $EthSpiDriverInit) -and (!$EthSpiProbe -or ($EthSpiReadOnly -and $EthSpiDriverInit))) {
    throw 'Select one SPI diagnostic option with -EthSpiProbe.'
}
if ($EthSpiProbe -and !$EthPower) {
    throw '-EthSpiProbe requires -EthPower.'
}
if ($EthLiveIna -and (!$EthPower -or $EthPreflight -or $EthInputOnly -or $EthLoadPulse)) {
    throw '-EthLiveIna requires the full Ethernet power sequence.'
}
if ($EthLoadPulse -and (!$EthPower -or $EthPreflight -or $EthInputOnly -or $PSBoundParameters.ContainsKey('EthClockSettleMs'))) {
    throw '-EthLoadPulse requires -EthPower by itself.'
}
if ($EthManualReset -and !$EthPowerGoodInput) { throw '-EthManualReset requires -EthPowerGoodInput.' }
if ($EthPowerGoodInput -and !$EthInputOnly) { throw '-EthPowerGoodInput requires -EthInputOnly.' }
if (($EthPreflight -or $EthInputOnly) -and
    (!$EthPower -or ($EthPreflight -and $EthInputOnly) -or $PSBoundParameters.ContainsKey('EthClockSettleMs'))) {
    throw 'Select one Ethernet diagnostic stage with -EthPower and no clock release option.'
}
if ($PSBoundParameters.ContainsKey('EthClockSettleMs') -and !$EthPower) {
    throw '-EthClockSettleMs requires -EthPower.'
}
if ($EthPower -and ($FromNor -or $Adc -or $Adc2 -or $Sense1V8 -or $Sense1V15 -or
        $AdcScan -or $InaDiag -or $BoardDiag -or $Sfp0SwitchTest -or $Sfp1SwitchTest)) {
    throw 'Select -EthPower by itself as a RAM application.'
}
if ($Sense1V8 -and $Sense1V15) { throw 'Select one external ADC input.' }
if ($Adc2 -or $Sense1V8 -or $Sense1V15) { $Adc = $true }
if (($Sfp0SwitchTest -or $Sfp1SwitchTest) -and ($Adc -or $AdcScan -or $FromNor -or ($Sfp0SwitchTest -and $Sfp1SwitchTest))) { throw 'Run the SFP0 RAM test by itself.' }
if (($Adc -or $AdcScan) -and $FromNor) { throw 'The ADC test is loaded by SWD into SRAM.' }
if ($InaDiag -and ($Adc -or $AdcScan -or $FromNor -or $Sfp0SwitchTest -or $Sfp1SwitchTest)) { throw 'Run the INA RAM test by itself.' }
if ($BoardDiag -and ($Adc -or $AdcScan -or $FromNor -or $InaDiag -or $Sfp0SwitchTest -or $Sfp1SwitchTest)) { throw 'Run the board diagnostic by itself.' }
if ($SfpPowerProbe -and ($SfpCage -lt 0 -or $SfpTelemetry)) { throw 'Select one cage for the standalone power probe.' }
if ($SfpTelemetry -and $SfpCage -lt 0) { throw 'Select a cage for SFP telemetry.' }
if ($SfpCage -ge 0 -and ($EthPower -or $FromNor -or $Adc -or $AdcScan -or
        $InaDiag -or $BoardDiag -or $Sfp0SwitchTest -or $Sfp1SwitchTest)) {
    throw 'Run the SFP cage diagnostic as a standalone RAM application.'
}
$plugins = "$CubeIdeRoot\plugins"
$gcc = Get-ChildItem -LiteralPath $plugins -Recurse -Filter arm-none-eabi-gcc.exe | Select-Object -First 1
$cli = Get-ChildItem -LiteralPath $plugins -Recurse -Filter STM32_Programmer_CLI.exe | Select-Object -First 1
if (!$gcc -or !$cli) { throw 'STM32 tools not found.' }
$objcopy = Join-Path $gcc.DirectoryName 'arm-none-eabi-objcopy.exe'

Push-Location -LiteralPath $PSScriptRoot
try {
    New-Item -Path build -ItemType Directory -Force | Out-Null
    $flags = @('-mcpu=cortex-m55', '-mthumb', '-mfloat-abi=soft', '-Os', '-g3',
        '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-ffunction-sections',
        '-fdata-sections', '-nostdlib', '-Wl,--gc-sections', '-T', 'ram.ld')
    $appAddress = if ($EthIperf -or $RavenStage2) { '0x341A0000' } elseif ($EthSfpLive) { '0x34183000' } else { '0x34184000' }
    $appStack = if ($EthIperf -or $RavenStage2) { '0x341E0000' } else { '0x34188000' }
    if ($FromNor) {
        $loaderFlags = @('-DAPP_LOADER=1')
        if ($EthernetNorLoader) { $loaderFlags += '-DETHERNET_NOR_LOADER=1' }
        & $gcc.FullName @flags @loaderFlags startup.S ram-handoff.S nor-programmer.c -o build/handoff.elf
    } else {
        $heartbeatFlags = @()
        if ($RavenStage2) { $heartbeatFlags = @('-DRAVEN_HANDOFF_LED', 'raven-heartbeat.c') }
        & $gcc.FullName @flags @heartbeatFlags "-DRAM_APP_START=$appAddress" "-DRAM_APP_STACK=$appStack" startup.S ram-handoff.S -o build/handoff.elf
    }
    if ($LASTEXITCODE -ne 0) { throw 'Handoff loader build failed.' }
    $appFlags = @()
    $appName = 'application'
    if ($Adc) {
        $appFlags = @('-DAPP_ADC_RAIL', 'adc-rail.c', "-DADC_CLOCK_DIV=${AdcClockDiv}u", "-DADC_SAMPLE_CODE=${AdcSampleCode}u")
        $appName = 'adc-application'
        if ($Adc2) {
            $appFlags += '-DAPP_ADC2'
            $appName = 'adc2-application'
        }
        if ($Sense1V8) {
            $appFlags += '-DADC_SENSE_CHANNEL=0u'
            $appName += '-1v8'
        }
        if ($AdcBandgap) { $appFlags += '-DAPP_ADC_BANDGAP' }
        if ($AdcNoPcsel) { $appFlags += '-DAPP_ADC_NO_PCSEL' }
        if ($AdcSkipCalibration) {
            $appFlags += '-DAPP_ADC_SKIP_CALIBRATION'
            $appName += '-no-cal'
        }
        if ($AdcExternalOnly) {
            $appFlags += '-DAPP_ADC_EXTERNAL_ONLY'
            $appName += '-external'
        }
        if ($Sense1V15) {
            $appFlags += '-DADC_SENSE_1V15'
            $appName += '-1v15'
        }
    }
    if ($AdcScan) {
        $appFlags = @('-DAPP_ADC_SCAN', 'adc-rail.c')
        $appName = 'adc-scan'
        if ($AdcExternalOnly) {
            $appFlags += '-DAPP_ADC_EXTERNAL_ONLY'
            $appName += '-external'
        }
    }
    if ($Sfp0SwitchTest) {
        $appFlags = @('-DAPP_SFP0_SWITCH_TEST')
        $appName = 'sfp0-switch-test'
    }
    if ($Sfp1SwitchTest) {
        $appFlags = @('-DAPP_SFP1_SWITCH_TEST')
        $appName = 'sfp1-switch-test'
    }
    if ($InaDiag) {
        $appFlags = @('-DAPP_INA_DIAG', 'ina-diag.c')
        $appName = 'ina-diag'
    }
    if ($EthPower) {
        $appFlags = @('-DAPP_ETH_POWER', '-DAPP_ADC_EXTERNAL_ONLY', 'adc-rail.c', 'eth-power.c')
        $appName = 'eth-power'
        if ($EthLiveIna) {
            $appFlags += @('-DETH_POWER_LIVE_INA', 'ina-diag.c')
            $appName = 'eth-power-live-ina'
        }
        if ($EthLoadPulse) {
            $appFlags += '-DETH_LOAD_PULSE'
            $appName = 'eth-load-pulse'
        }
        if ($EthPreflight) {
            $appFlags += '-DETH_POWER_PREFLIGHT'
            $appName = 'eth-power-preflight'
        }
        if ($EthInputOnly) {
            $appFlags += '-DETH_POWER_INPUT_ONLY'
            $appName = 'eth-power-input-only'
            if ($EthPowerGoodInput) {
                $appFlags += '-DETH_POWER_PGOOD_INPUT'
                $appName = 'eth-power-two-inputs'
            }
            if ($EthManualReset) {
                $appFlags += '-DETH_POWER_MANUAL_RESET'
                $appName = 'eth-power-manual-reset'
            }
        }
        if ($EthSpiProbe -or $PSBoundParameters.ContainsKey('EthClockSettleMs')) {
            $appFlags += "-DETH_CLOCK_SETTLE_MS=${EthClockSettleMs}u"
            $appName += '-release'
        }
        if ($EthSpiProbe) {
            $appFlags += @('-DETH_POWER_SPI_PROBE', 'eth-spi-probe.c')
            $appName += '-spi'
            if ($EthSpiReadOnly) {
                $appFlags += '-DETH_SPI_READ_ONLY'
                $appName += '-read-only'
                if ($EthSpiProof) {
                    $appFlags += '-DETH_SPI_PROOF'
                    $appName += '-proof'
                    if ($EthSpiWriteProof) {
                        $appFlags += '-DETH_SPI_WRITE_PROOF'
                        $appName += '-write'
                    }
                    if ($EthSpiCoreInit) {
                        $appFlags += '-DETH_SPI_CORE_INIT'
                        $appName += '-core'
                        if ($EthSfpLink) {
                            $appFlags += @('-DETH_SFP_LINK', 'eth-sfp-link.c')
                            $appName += '-sfp-link'
                            if ($EthSfpLoopback) {
                                $appFlags += '-DETH_SFP_LOOPBACK'
                                $appName += '-internal'
                            }
                            if ($EthSfpForward) { $appFlags += '-DETH_SFP_FORWARD' }
                            if ($EthSfpLive) {
                                $appFlags += @('-Wl,--defsym=__sfp_live_image=1', '-DETH_SFP_LIVE', 'sfp-telemetry.c')
                                $appName += '-telemetry'
                            }
                        }
                        if ($EthRgmiiClock) {
                            $appFlags += '-DETH_RGMII_CLOCK'
                            $appName += '-rgmii-clock'
                            if ($EthRgmiiFrame) {
                                $appFlags += @('-DETH_RGMII_FRAME','-DETH_SPI_FORWARD','-DETH_SPI_PORT0','eth-rgmii-frame.c',"-DETH_RGMII_PEER_OCTET=${EthRgmiiPeerOctet}u")
                                $appName += '-frame'
                                if ($EthRgmiiUdp) {
                                    $appFlags += '-DETH_RGMII_UDP'
                                    $appName += '-udp'
                                }
                            }
                        }
                        if ($EthSpiPort0) {
                            $appFlags += '-DETH_SPI_PORT0'
                            if ($EthSpiPort1) {
                                $appFlags += '-DETH_SPI_PHY_ADDRESS=2u'
                                $appName += '-port1'
                            } else {
                                $appName += '-port0'
                                if ($EthSpiForward) {
                                    $appFlags += '-DETH_SPI_FORWARD'
                                    $appName += '-forward'
                                }
                            }
                        }
                    }
                }
            }
            if ($EthSpiDriverInit) {
                $appFlags += '-DETH_SPI_DRIVER_INIT'
                $appName += '-driver-init'
            }
        }
    }
    if ($BoardDiag) {
        $appFlags = @('-DAPP_BOARD_DIAG', '-DAPP_ADC_SCAN', 'adc-rail.c', 'ina-diag.c')
        $appName = 'board-diag'
    }
    if ($SfpCage -ge 0) {
        $appFlags = @("-DAPP_SFP_CAGE=$SfpCage", 'sfp-cage.c')
        $appName = "sfp-cage-$SfpCage"
        if ($SfpPowerProbe) {
            $appFlags += '-DAPP_SFP_POWER_PROBE'
            $appName += '-power-probe'
        }
        if ($SfpTelemetry) {
            $appFlags += @('-DAPP_SFP_TELEMETRY', '-DAPP_ADC2', 'adc-rail.c', 'sfp-telemetry.c')
            $appName += '-telemetry'
        }
    }
    if ($RavenBridge) {
        $localOctet = 41 + $RavenBridge
        $appFlags += @('-flto', '-DETH_RAVEN_BRIDGE', '-Wl,--defsym=__bridge_image=1', "-DETH_LOCAL_OCTET=${localOctet}u")
        $appName = "raven$RavenBridge-bridge"
        if ($RavenStage2) {
            if ($RavenRj45Port1) { $appFlags += '-DRAVEN_COPPER_PORT=1u' }
            if ($RavenRj45Auto) { $appFlags += '-DRAVEN_COPPER_AUTO' }
            $appFlags += @('-Wl,--defsym=__raven_dom_image=1', '-DETH_RAVEN_STAGE2', 'sfp-telemetry.c', "-DRAVEN_BOARD_ID=${RavenBridge}u")
            $appName = "raven$RavenBridge-stage2"
            if ($RavenStandalone) {
                $appFlags += @('-DRAVEN_STANDALONE', '-DETH_POWER_LIVE_INA', 'ina-diag.c')
                $appName = "raven$RavenBridge-standalone"
                if ($RavenOpticalFailover) {
                    $appFlags += '-DRAVEN_OPTICAL_FAILOVER'
                    $appName = "raven$RavenBridge-optical"
                }
                if ($RavenFrerProbe) {
                    $appFlags += '-DRAVEN_FRER_PROBE'
                    $appName = "raven$RavenBridge-frer-probe"
                    if ($RavenFrerTrial) {
                        $appFlags += @('-DRAVEN_FRER_CLASSIFIER', '-DRAVEN_FRER_TRIAL')
                        $appName = "raven$RavenBridge-frer-trial"
                        if ($RavenFrerWarning) {
                            $appFlags += '-DRAVEN_FRER_WARNING'
                            $appName = "raven$RavenBridge-frer-warning"
                            if ($RavenTelemetry) {
                                $appFlags += '-DRAVEN_TELEMETRY'
                                $appName = "raven$RavenBridge-demo"
                            }
                            if ($RavenFrerScripted) {
                                $appFlags += "-DRAVEN_FRER_SCRIPTED"
                                $appName = "raven$RavenBridge-frer-scripted"
                                if ($RavenReceiverLed) {
                                    $appFlags += '-DRAVEN_RECEIVER_LED'
                                    $appName = "raven$RavenBridge-frer-receiver-led"
                                }
                            }
                        }
                    }
                    if ($RavenFrerClassifier) {
                        $appFlags += '-DRAVEN_FRER_CLASSIFIER'
                        $appName = 'raven1-frer-classifier'
                        if ($RavenFrerAnyMac) { $appFlags += '-DRAVEN_FRER_ANY_MAC' }
                    }
                }
            }
        }
    }
    if ($Sfp1Peer) {
        $appFlags += @('-DETH_SFP1_PEER', '-DETH_SFP_LIVE', 'sfp-telemetry.c', '-Wl,--defsym=__bridge_image=1')
        $appName = 'sfp1-peer'
    }
    $libraries = @()
    if ($EthIperf) {
        $lwip = 'third_party/lwip/src'
        $core = @('def','inet_chksum','init','ip','mem','memp','netif','pbuf','stats','tcp','tcp_in','tcp_out','timeouts')
        $ipv4 = @('etharp','icmp','ip4','ip4_addr')
        $appFlags += @('-DETH_RGMII_IPERF', '-Wl,--defsym=__iperf_image=1', '-Ilwip-port',
                       "-I$lwip/include", "$lwip/netif/ethernet.c", "$lwip/apps/lwiperf/lwiperf.c", 'eth-iperf.c')
        $appFlags += @($core | ForEach-Object { "$lwip/core/$_.c" })
        $appFlags += @($ipv4 | ForEach-Object { "$lwip/core/ipv4/$_.c" })
        $libraries = @('-Wl,--start-group', '-lc', '-lgcc', '-Wl,--end-group')
        $appName += '-iperf2'
    }
    & $gcc.FullName @flags '-Wl,--defsym=__app_image=1' -DAPP_HEARTBEAT startup.S main.c @appFlags @libraries -o "build/$appName.elf"
    if ($LASTEXITCODE -ne 0) { throw 'Application build failed.' }
    foreach ($name in 'handoff',$appName) {
        & $objcopy -O binary "build/$name.elf" "build/$name.bin"
        if ($LASTEXITCODE -ne 0) { throw "Could not generate $name binary." }
    }

    if ($BuildOnly) { return }

    $loader = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'build\handoff.bin'))
    if ($EthIperf -and (!$EthSfpForward -or $EthSfpLive -or $EthLiveIna -or $EthRgmiiUdp -or $FromNor)) {
    throw 'The iperf2 image requires standalone SRAM SFP forwarding.'
}
if ($EthSfpLive -and $loader.Length -gt (0x34183000 - 0x34180400)) {
        throw 'Handoff image overlaps the live telemetry application.'
    }
    $entry = [BitConverter]::ToUInt32($loader, 4)
    $pc = 'PC=0x{0:X8}' -f ($entry -band [uint32]4294967294)
    if ($SfpCage -ge 0 -or $AdcScan -or $InaDiag -or $BoardDiag -or $EthPower -or $EthernetNorLoader) {
        & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -rst
        if ($LASTEXITCODE -ne 0) { throw 'Reset failed before the RAM diagnostic. Check development boot and ST-LINK.' }
        Start-Sleep -Milliseconds 500
    }
    $downloadApp = @()
    if (!$FromNor) { $downloadApp = @('-d', "build/$appName.bin", $appAddress, '-v') }
    $clearLog = @()
    if ($SfpCage -ge 0) { $clearLog = @('-w32', '0x34187100', '0') }
    if ($EthernetNorLoader) { $clearLog = @('-w32', '0x34183000', '0', '-w32', '0x34187100', '0') }
    if ($EthSfpLink) { $clearLog += @('-w32', '0x34187600', '0') }
    if ($EthRgmiiClock) { $clearLog += @('-w32', '0x34187460', '0', '-w32', '0x34187464', '0') }
    if ($EthIperf) { $clearLog += @('-w32', '0x34187A40', '0') }
    if ($EthRgmiiFrame) { $clearLog += @('-w32', '0x34187500', '0') }
    & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -halt @downloadApp -d build/handoff.bin 0x34180400 -v @clearLog -coreReg $pc -run
    if ($LASTEXITCODE -ne 0) { throw 'RAM handoff launch failed.' }
} finally {
    Pop-Location
}
