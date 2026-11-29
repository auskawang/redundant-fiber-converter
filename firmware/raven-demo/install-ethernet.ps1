param(
    [switch]$Program, [switch]$UpdateApplication,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $PSScriptRoot
try {
    if (!(Test-Path -LiteralPath 'build\handoff-fsbl.bin')) {
        throw 'The known existing handoff FSBL (build\handoff-fsbl.bin) is required for the guarded upgrade.'
    }

    $appOptions = @{
        BuildOnly = $true
        EthPower = $true
        EthLiveIna = $true
        EthSpiProbe = $true
        EthSpiReadOnly = $true
        EthSpiProof = $true
        EthSpiCoreInit = $true
        EthSpiPort0 = $true
        EthSpiForward = $true
        CubeIdeRoot = $CubeIdeRoot
    }
    .\run-handoff.ps1 @appOptions
    $appPath = 'build\eth-power-live-ina-release-spi-read-only-proof-core-port0-forward.bin'
    $payload = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot $appPath))
    $slotSize = 8192
    $base = 0x34184000
    if ($payload.Length -lt 64 -or $payload.Length -gt ($slotSize - 12)) {
        throw 'The Ethernet application does not fit the reserved two-sector NOR slot.'
    }
    $entry = [BitConverter]::ToUInt32($payload, 4)
    if ([BitConverter]::ToUInt32($payload, 0) -ne 0x34188000 -or !($entry -band 1) -or
        $entry -lt ($base + 64) -or ($entry - 1) -ge ($base + $payload.Length)) {
        throw 'The Ethernet application vectors do not match the SRAM handoff.'
    }
    $crc = [uint32]::MaxValue
    foreach ($byte in $payload) {
        $crc = $crc -bxor $byte
        for ($bit = 0; $bit -lt 8; ++$bit) {
            $low = $crc -band 1
            $crc = $crc -shr 1
            if ($low) { $crc = $crc -bxor [uint32]3988292384 }
        }
    }
    $header = [BitConverter]::GetBytes([uint32]0x31505652) +
        [BitConverter]::GetBytes([uint32]$payload.Length) + [BitConverter]::GetBytes([uint32](-bnot $crc))
    $padding = [byte[]]::new($slotSize - $header.Length - $payload.Length)
    for ($i = 0; $i -lt $padding.Length; ++$i) { $padding[$i] = 0xff }
    [IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'build\ethernet-application-nor.bin'),
        [byte[]]($header + $payload + $padding))

    if ($UpdateApplication) {
        .\program-nor.ps1 -EthernetApplication -UpdateEthernetApplication -Program -BuildOnly:(!$Program) -CubeIdeRoot $CubeIdeRoot
        return
    }

    .\run-handoff.ps1 -BuildOnly -FromNor -EthernetNorLoader -CubeIdeRoot $CubeIdeRoot
    $signer = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_SigningTool_CLI.exe |
        Select-Object -First 1
    if (!$signer) { throw 'STM32 SigningTool was not found.' }
    $loader = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'build\handoff.bin'))
    $entry = '0x{0:X8}' -f [BitConverter]::ToUInt32($loader, 4)
    $signArgs = @('-bin','build\handoff.bin','-nk','-iv','0x00000000','-of','0x80000000',
                  '-la','0x34180000','-ep',$entry,'-t','fsbl','-hv','2.3','-align','-o','build\ethernet-fsbl.bin')
    'y' | & $signer.FullName @signArgs
    if ($LASTEXITCODE -ne 0) { throw 'Ethernet FSBL packaging failed.' }
    $packaged = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'build\ethernet-fsbl.bin'))
    $payloadEnd = 1024 + $loader.Length
    if ($packaged.Length -lt $payloadEnd -or $packaged.Length -gt [Math]::Min(4096, $payloadEnd + 16)) {
        throw 'Unexpected Ethernet FSBL image length.'
    }
    for ($i = 0; $i -lt $loader.Length; ++$i) {
        if ($loader[$i] -ne $packaged[1024 + $i]) { throw 'Packaged FSBL payload differs from the build.' }
    }

    for ($i = $payloadEnd; $i -lt $packaged.Length; ++$i) {
        if ($packaged[$i] -ne 0) { throw 'Unexpected FSBL alignment padding.' }
    }

    if ($Program) {
        .\program-nor.ps1 -EthernetApplication -Program -CubeIdeRoot $CubeIdeRoot
        .\program-nor.ps1 -EthernetLoader -Program -CubeIdeRoot $CubeIdeRoot
    } else {
        .\program-nor.ps1 -EthernetApplication -Program -BuildOnly -CubeIdeRoot $CubeIdeRoot
        .\program-nor.ps1 -EthernetLoader -Program -BuildOnly -CubeIdeRoot $CubeIdeRoot
        'Built the Ethernet application and FSBL. No board connection was used.'
    }
} finally {
    Pop-Location
}
