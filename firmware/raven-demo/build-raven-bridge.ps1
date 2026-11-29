param([ValidateSet(1,2)][int]$Board = 1, [switch]$Standalone, [switch]$Frer, [switch]$Demo,
      [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $PSScriptRoot
try {
    if ($Demo) { $Frer = $true }
    if ($Frer) { $Standalone = $true }
    $variant = if ($Demo) { 'demo' } elseif ($Frer) { 'frer' } elseif ($Standalone) { 'standalone' } else { 'bridge' }
    $payloadSize = if ($Frer) { 24576 } elseif ($Standalone) { 16384 } else { 12288 }
    $appBase = if ($Standalone) { 0x341A0000 } else { 0x34184000 }
    $appStack = if ($Standalone) { 0x341E0000 } else { 0x34188000 }
    $loaderFlags = @()
    if ($Standalone) {
        $loaderFlags = @('-DRAVEN_STANDALONE_NOR=1', '-DRAM_APP_START=0x341A0000',
                         '-DRAM_APP_STACK=0x341E0000', 'raven-heartbeat.c')
    }
    if ($Frer) { $loaderFlags += '-DRAVEN_FRER_NOR=1' }
    if ($Demo) { $loaderFlags += "-DRAVEN_DEMO_NOR=1" }
    $frerFlags = @{}
    if ($Frer) {
        $frerFlags = @{ RavenFrerProbe = $true; RavenFrerTrial = $true; RavenFrerWarning = $true; RavenOpticalFailover = $true }
    }
    if ($Demo) { $frerFlags.RavenTelemetry = $true }
    & .\run-handoff.ps1 -RavenBridge $Board -RavenStage2:$Standalone -RavenStandalone:$Standalone -BuildOnly -CubeIdeRoot $CubeIdeRoot @frerFlags
    $appVariant = if ($Demo) { "demo" } elseif ($Frer) { "frer-warning" } else { $variant }
    $app = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "build\raven$Board-$appVariant.bin"))
    $entry = [BitConverter]::ToUInt32($app, 4)
    if ($app.Length -gt ($payloadSize - 12) -or [BitConverter]::ToUInt32($app, 0) -ne $appStack -or
        !($entry -band 1) -or $entry -lt ($appBase + 65) -or $entry -ge ($appBase + $app.Length)) {
        throw 'Invalid bridge payload size or vector table.'
    }
    $crc = [uint32]::MaxValue
    foreach ($byte in $app) {
        $crc = $crc -bxor $byte
        for ($bit = 0; $bit -lt 8; $bit++) {
            $low = $crc -band 1
            $crc = $crc -shr 1
            if ($low) { $crc = $crc -bxor [uint32]3988292384 }
        }
    }
    $image = [byte[]]::new($payloadSize)
    for ($i = 12 + $app.Length; $i -lt $image.Length; ++$i) { $image[$i] = 255 }
    [BitConverter]::GetBytes([uint32]0x31505652).CopyTo($image, 0)
    [BitConverter]::GetBytes([uint32]$app.Length).CopyTo($image, 4)
    [BitConverter]::GetBytes([uint32](-bnot $crc)).CopyTo($image, 8)
    $app.CopyTo($image, 12)
    [IO.File]::WriteAllBytes((Join-Path $PSScriptRoot "build\raven$Board-$variant-nor.bin"), $image)

    $plugins = Join-Path $CubeIdeRoot 'plugins'
    $gcc = Get-ChildItem -LiteralPath $plugins -Recurse -Filter arm-none-eabi-gcc.exe | Select-Object -First 1
    $signer = Get-ChildItem -LiteralPath $plugins -Recurse -Filter STM32_SigningTool_CLI.exe | Select-Object -First 1
    if (!$gcc -or !$signer) { throw 'STM32 tools not found.' }
    & $gcc.FullName -mcpu=cortex-m55 -mthumb -mfloat-abi=soft -Os -Wall -Wextra -Werror -ffreestanding `
        -ffunction-sections -fdata-sections -nostdlib '-Wl,--gc-sections' -T ram.ld `
        -DAPP_LOADER=1 -DETHERNET_NOR_LOADER=1 -DRAVEN_BRIDGE_NOR_LOADER=1 @loaderFlags `
        startup.S ram-handoff.S nor-programmer.c -o "build/raven-$variant-loader.elf"
    if ($LASTEXITCODE -ne 0) { throw 'Bridge loader build failed.' }
    & (Join-Path $gcc.DirectoryName 'arm-none-eabi-objcopy.exe') -O binary "build/raven-$variant-loader.elf" "build/raven-$variant-loader.bin"
    if ($LASTEXITCODE -ne 0) { throw 'Bridge loader binary generation failed.' }
    $loader = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "build\raven-$variant-loader.bin"))
    $reset = '0x{0:X8}' -f [BitConverter]::ToUInt32($loader, 4)
    'y' | & $signer.FullName -bin "build/raven-$variant-loader.bin" -nk -iv 0x00000000 -of 0x80000000 `
        -la 0x34180000 -ep $reset -t fsbl -hv 2.3 -align -o "build/raven-$variant-fsbl-signed.bin"
    if ($LASTEXITCODE -ne 0) { throw 'Bridge FSBL packaging failed.' }
    $fsbl = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "build\raven-$variant-fsbl-signed.bin"))
    if ($fsbl.Length -lt (0x400 + $loader.Length) -or $fsbl.Length -gt 4096) { throw 'Bridge FSBL size is invalid.' }
    for ($i = 0; $i -lt $loader.Length; ++$i) {
        if ($fsbl[0x400 + $i] -ne $loader[$i]) { throw 'Bridge FSBL payload verification failed.' }
    }
    $primary = [byte[]]::new(4096)
    $fsbl.CopyTo($primary, 0)
    for ($i = $fsbl.Length; $i -lt $primary.Length; ++$i) { $primary[$i] = 255 }
    [IO.File]::WriteAllBytes((Join-Path $PSScriptRoot "build\raven-$variant-primary-sector.bin"), $primary)
    $offset = if ($Demo) { '0xA0000' } elseif ($Frer) { '0x94000' } elseif ($Standalone) { '0x90000' } else { '0x84000' }
    "Built RAVEN$Board $variant payload at NOR offset $offset and common FSBL."
} finally { Pop-Location }
