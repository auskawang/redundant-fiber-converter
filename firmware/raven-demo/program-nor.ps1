param(
    [switch]$Program, [ValidateSet(0,1,2)][int]$RavenBridge = 0, [switch]$RavenBridgeLoader, [switch]$RavenStandalone, [switch]$RavenFrer, [switch]$RavenDemo, [string]$ExpectedPrimary, [switch]$Application, [switch]$Backup, [switch]$PrimaryLoader,
    [switch]$ReadDemo, [string]$ExpectedDemo, [switch]$BuildOnly, [switch]$EthernetApplication, [switch]$EthernetLoader, [switch]$ReadPrimary, [switch]$UpdateEthernetApplication, [switch]$AdcDiagnostic, [switch]$RestoreApplication,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

if ($RavenDemo) { $RavenFrer = $true }
$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $PSScriptRoot
try {
    if (!(Test-Path -LiteralPath 'build\blink-fsbl.bin')) {
        & .\build-fsbl.ps1 -CubeIdeRoot $CubeIdeRoot
    }
    if ($AdcDiagnostic -or $RestoreApplication) {
        $Application = $true
    }
    if ($AdcDiagnostic -and $RestoreApplication) {
        throw 'Select either the diagnostic or the normal application.'
    }
    if (@($Application, $Backup, $PrimaryLoader, $EthernetApplication, $EthernetLoader, ($RavenBridge -ne 0), $RavenBridgeLoader).Where({ $_ }).Count -gt 1) {
        throw 'Select one NOR target.'
    }
    if ($RavenBridge) {
        $imagePath = "build\raven$RavenBridge-bridge-nor.bin"
        $targetFlags = @('-DSTAGE_BRIDGE_APPLICATION=1', '-DNOR_OFFSET=0x84000')
        $offset = '0x84000'
    } elseif ($RavenBridgeLoader) {
        $imagePath = 'build\raven-bridge-primary-sector.bin'
        $targetFlags = @('-DSTAGE_BRIDGE_LOADER=1')
        $offset = '0x0'
    } elseif ($EthernetApplication) {
        $imagePath = 'build\ethernet-application-nor.bin'
        $targetFlags = @('-DSTAGE_ETHERNET_APPLICATION=1', '-DNOR_OFFSET=0x82000')
        $offset = '0x82000'
    } elseif ($EthernetLoader) {
        $imagePath = 'build\ethernet-fsbl.bin'
        $targetFlags = @('-DSTAGE_ETHERNET_LOADER=1')
        $offset = '0x0'
    } elseif ($Application) {
        & .\run-handoff.ps1 -BuildOnly -CubeIdeRoot $CubeIdeRoot
        if ($AdcDiagnostic -or $RestoreApplication) {
            & .\run-handoff.ps1 -BuildOnly -Sense1V8 -CubeIdeRoot $CubeIdeRoot
        }
        $payloadNames = @('application')
        if ($AdcDiagnostic -or $RestoreApplication) {
            $payloadNames += 'adc-application-1v8'
        }
        foreach ($name in $payloadNames) {
            $app = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "build\$name.bin"))
            $crc = [uint32]::MaxValue
            foreach ($byte in $app) {
                $crc = $crc -bxor $byte
                for ($bit = 0; $bit -lt 8; $bit++) {
                    $low = $crc -band 1
                    $crc = $crc -shr 1
                    if ($low) { $crc = $crc -bxor [uint32]3988292384 }
                }
            }
            $header = [BitConverter]::GetBytes([uint32]0x31505652) +
                [BitConverter]::GetBytes([uint32]$app.Length) + [BitConverter]::GetBytes([uint32](-bnot $crc))
            [IO.File]::WriteAllBytes((Join-Path $PSScriptRoot "build\$name-nor.bin"), [byte[]]($header + $app))
        }
        $imagePath = 'build\application-nor.bin'
        $targetFlags = @('-DSTAGE_APPLICATION=1', '-DNOR_OFFSET=0x80000')
        if ($AdcDiagnostic) {
            $imagePath = 'build\adc-application-1v8-nor.bin'
            $targetFlags += '-DSTAGE_ADC_DIAGNOSTIC=1'
        } elseif ($RestoreApplication) {
            $targetFlags += '-DRESTORE_APPLICATION=1'
        }
        $offset = '0x80000'
    } elseif ($Backup) {
        $imagePath = 'build\blink-fsbl.bin'
        $targetFlags = @('-DNOR_OFFSET=0x40000')
        $offset = '0x40000'
    } elseif ($PrimaryLoader) {
        $imagePath = 'build\handoff-fsbl.bin'
        $targetFlags = @('-DSTAGE_LOADER=1')
        $offset = '0x0'
    } else {
        $imagePath = 'build\blink-fsbl.bin'
        $targetFlags = @()
        $offset = '0x0'
    }

    if ($ReadPrimary) {
        if ($Program -or !$EthernetLoader) { throw '-ReadPrimary requires -EthernetLoader without -Program.' }
        $targetFlags += '-DDUMP_PRIMARY=1'
    }

    if ($RavenFrer) { $RavenStandalone = $true }
    if ($RavenStandalone) {
        if (!$RavenBridge -and !$RavenBridgeLoader) { throw 'Choose a RAVEN board image or its loader.' }
        $targetFlags += '-DRAVEN_STANDALONE_NOR=1'
        if ($RavenBridge) {
            $imagePath = "build\raven$RavenBridge-standalone-nor.bin"
            $targetFlags = @('-DSTAGE_BRIDGE_APPLICATION=1', '-DRAVEN_STANDALONE_NOR=1', '-DNOR_OFFSET=0x90000')
            $offset = '0x90000'
        } else {
            $imagePath = 'build\raven-standalone-primary-sector.bin'
        }
    }

    if ($RavenFrer) {
        $targetFlags += '-DRAVEN_FRER_NOR=1'
        if ($RavenBridge) {
            $imagePath = "build\raven$RavenBridge-frer-nor.bin"
            $targetFlags = @('-DSTAGE_BRIDGE_APPLICATION=1', '-DRAVEN_STANDALONE_NOR=1', '-DRAVEN_FRER_NOR=1', '-DNOR_OFFSET=0x94000')
            $offset = '0x94000'
        } else {
            $imagePath = 'build\raven-frer-primary-sector.bin'
        }
    }

    if ($RavenDemo) {
        $targetFlags += '-DRAVEN_DEMO_NOR=1'
        if ($RavenBridge) {
            $targetFlags = $targetFlags | Where-Object { $_ -ne '-DNOR_OFFSET=0x94000' }
            $targetFlags += '-DNOR_OFFSET=0xA0000'
            $imagePath = "build\raven$RavenBridge-demo-nor.bin"
            $offset = '0xA0000'
        } else {
            $imagePath = 'build\raven-demo-primary-sector.bin'
        }
    }
    if ($RavenStandalone -and $RavenBridgeLoader -and $Program -and !$BuildOnly -and !$ExpectedPrimary) {
        throw 'Back up this board primary sector with -EthernetLoader -ReadPrimary, then pass that file to -ExpectedPrimary.'
    }

    $previousDownload = @()
    if ($ExpectedPrimary) {
        if (!$RavenBridgeLoader -or !$Program) {
            throw '-ExpectedPrimary requires -RavenBridgeLoader -Program.'
        }
        $expected = Get-Item -LiteralPath $ExpectedPrimary
        if ($expected.Length -ne 4096) { throw 'Expected a 4096-byte primary NOR backup.' }
        $targetFlags += '-DCHECK_PRIMARY_SNAPSHOT=1'
        $previousDownload = @('-d', $expected.FullName, '0x34187000', '-v')
    }
    if ($RavenBridge) {
        $previousDownload = @('-d', $imagePath, '0x34184000', '-v')
    }
    if ($UpdateEthernetApplication) {
        if (!$EthernetApplication -or !$Program) { throw '-UpdateEthernetApplication requires -EthernetApplication -Program.' }
        $previous = 'build\ethernet-application-before-clock-fix.bin'
        if ((Get-Item -LiteralPath $previous).Length -ne 8192 -or
            (Get-Item -LiteralPath $imagePath).Length -ne 8192) {
            throw 'Expected complete two-sector previous and replacement Ethernet images.'
        }
        $targetFlags += '-DSTAGE_ETHERNET_UPDATE=1'
        $previousDownload = @('-d', $previous, '0x34184000', '-v')
    }
    if ($ReadDemo -or $ExpectedDemo) {
        if (!$RavenBridge -or !$RavenDemo -or ($ReadDemo -and $Program) -or ($ExpectedDemo -and !$Program)) {
            throw 'Use -ReadDemo or -Program -ExpectedDemo with a board-specific -RavenBridge and -RavenDemo.'
        }
        if ($ReadDemo) { $targetFlags += '-DDUMP_DEMO=1' }
        else {
            $expected = Get-Item -LiteralPath $ExpectedDemo
            if ($expected.Length -ne 24576) { throw 'Expected a complete 24576-byte demo-slot backup.' }
            $targetFlags += '-DSTAGE_DEMO_UPDATE=1'
            $previousDownload += @('-d', $expected.FullName, '0x34190000', '-v')
        }
    }
    $imageSize = (Get-Item -LiteralPath $imagePath).Length
    $maxImageSize = if ($RavenBridge -and $RavenFrer) { 24576 } elseif ($RavenBridge -and $RavenStandalone) { 16384 } elseif ($RavenBridge) { 12288 } elseif ($EthernetApplication) { 8192 } else { 4096 }
    if ($imageSize -le 12 -or $imageSize -gt $maxImageSize) {
        throw "NOR image exceeds its $maxImageSize-byte slot."
    }

    if ($RavenBridge -and $imageSize -ne $maxImageSize) { throw 'Expected a complete RAVEN application slot image.' }

    $plugins = "$CubeIdeRoot\plugins"
    $gcc = Get-ChildItem -LiteralPath $plugins -Recurse -Filter arm-none-eabi-gcc.exe | Select-Object -First 1
    $cli = Get-ChildItem -LiteralPath $plugins -Recurse -Filter STM32_Programmer_CLI.exe | Select-Object -First 1
    if (!$gcc -or !$cli) { throw 'STM32 build or programming tools not found.' }

    $writeMode = [int]$Program.IsPresent
    $gccArgs = @(
        '-mcpu=cortex-m55', '-mthumb', '-mfloat-abi=soft', '-std=c11', '-Os'
        '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-ffunction-sections', '-fdata-sections'
        '-nostdlib', '-Wl,--gc-sections,--defsym=__image_limit=0x34183000', '-T', 'ram.ld'
        "-DPROGRAM_NOR=$writeMode", 'startup.S', 'nor-image.S', 'nor-programmer.c', '-o', 'build/nor-programmer.elf'
    )
    & $gcc.FullName @gccArgs @targetFlags
    if ($LASTEXITCODE -ne 0) { throw 'NOR programmer build failed.' }
    $loader = 'build\nor-programmer.bin'
    & "$($gcc.DirectoryName)\arm-none-eabi-objcopy.exe" -O binary build/nor-programmer.elf $loader
    if ($LASTEXITCODE -ne 0) { throw 'NOR programmer binary generation failed.' }
    $bytes = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot $loader))
    if ($bytes.Length -gt (0x34183000 - 0x34180400)) { throw 'Loader overlaps its result area.' }
    if ($BuildOnly) { return }

    $entry = [BitConverter]::ToUInt32($bytes, 4)
    $pc = 'PC=0x{0:X8}' -f ($entry -band [uint32]4294967294)
    $connect = @('-c', 'port=SWD', 'mode=HOTPLUG', 'freq=100')
    & $cli.FullName @connect -halt @previousDownload -d $loader 0x34180400 -v -w32 0x34183000 0 -coreReg $pc -run
    if ($LASTEXITCODE -ne 0) { throw 'Could not start the RAM programmer. Check development boot and reset the board.' }

    $deadline = [Diagnostics.Stopwatch]::StartNew()
    $timeoutSeconds = if ($Program -and ($RavenBridge -or $RavenBridgeLoader)) { 90 } else { 30 }
    while ($deadline.Elapsed.TotalSeconds -lt $timeoutSeconds) {
        $result = & $cli.FullName @connect -r32 0x34183000 12
        $line = $result | Select-String '^0x34183000\s*:\s*([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})'
        if ($LASTEXITCODE -ne 0 -or !$line) { throw "Could not read the RAM programmer result: $result" }
        $fields = $line.Matches[0].Groups
        $status = [Convert]::ToUInt32($fields[1].Value, 16)
        if ($status -lt 2) { Start-Sleep -Milliseconds 250; continue }
        $id = $fields[2].Value
        $flash = [Convert]::ToUInt32($fields[3].Value, 16)
        if ($status -ne 2) { throw ('NOR operation failed (status 0x{0:X4}, JEDEC ID {1}, image check {2}, NOR offset {3}).' -f $status, $id, $flash, $offset) }
        if ($ReadPrimary -or $ReadDemo) {
            $snapshotAddress = if ($ReadDemo) { 0x34190000 } else { 0x34184000 }
            $snapshotSize = if ($ReadDemo) { 24576 } else { 4096 }
            $dump = & $cli.FullName @connect -r32 ('0x{0:X8}' -f $snapshotAddress) $snapshotSize
            if ($LASTEXITCODE -ne 0) { throw 'Could not read the primary-sector snapshot from SRAM.' }
            $snapshot = [byte[]]::new($snapshotSize)
            $count = 0
            foreach ($row in $dump) {
                if ($row -match '^\s*0x([0-9a-f]{8})\s*:\s*(.*)$') {
                    if ([Convert]::ToUInt32($Matches[1],16) -ne ($snapshotAddress + $count)) {
                        throw 'Unexpected address in NOR snapshot.'
                    }
                    foreach ($word in ($Matches[2].Trim() -split '\s+')) {
                        if ($word -notmatch '^[0-9a-f]{8}$' -or $count -ge $snapshotSize) {
                            throw 'Invalid word in NOR snapshot.'
                        }
                        [BitConverter]::GetBytes([Convert]::ToUInt32($word,16)).CopyTo($snapshot,$count)
                        $count += 4
                    }
                }
            }
            if ($count -ne $snapshotSize) { throw "Primary-sector snapshot yielded $count of $snapshotSize bytes." }
            $prefix = if ($ReadDemo) { "raven$RavenBridge-demo-backup" } else { 'primary-nor' }
            $backupPath = Join-Path $PSScriptRoot ('build\{0}-{1:yyyyMMdd-HHmmss-fff}.bin' -f $prefix, (Get-Date))
            [IO.File]::WriteAllBytes($backupPath,$snapshot)
            $region = if ($ReadDemo) { 'demo NOR slot' } else { 'primary NOR sector' }
            Write-Output "Saved $region to $backupPath"
            Write-Output ('SHA256 {0}' -f (Get-FileHash -LiteralPath $backupPath).Hash)
            if ($ReadDemo) { return }
            $known = foreach ($name in 'blink-fsbl','handoff-fsbl','ethernet-fsbl') {
                $path = Join-Path $PSScriptRoot "build\$name.bin"
                if (!(Test-Path -LiteralPath $path)) { continue }
                $candidate = [IO.File]::ReadAllBytes($path)
                if ($candidate.Length -gt $snapshot.Length) { continue }
                $same = $true
                for ($i = 0; $i -lt $snapshot.Length; ++$i) {
                    $expected = if ($i -lt $candidate.Length) { $candidate[$i] } else { 0xff }
                    if ($snapshot[$i] -ne $expected) { $same = $false; break }
                }
                if ($same) { $name }
            }
            if ($known) { Write-Output "Exact sector match: $($known -join ', ')" }
            else { Write-Output 'Primary NOR sector differs from the available bootloader images.' }
        }
        if ($Program) {
            Write-Output "JEDEC ID $id. Image programmed and verified at NOR offset $offset."
        } else {
            Write-Output "JEDEC ID $id. Fast Read at NOR offset $offset completed. Image check $flash (0=data present, 1=blank, 2=exact match)."
        }
        return
    }
    throw 'The RAM programmer did not finish. Leave the boot straps in development mode.'
} finally {
    Pop-Location
}
