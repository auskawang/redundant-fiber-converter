param(
    [switch]$Once,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI was not found.' }
$rails = @('3V3', '1V8', '1V15')
$shuntOhms = @(0.0025, 0.0025, 0.0025)
$lastSequence = 0
$retry = 0
do {
    $result = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187100 48 -r32 0x34187108 4
    if ($LASTEXITCODE -ne 0) { throw ($result -join [Environment]::NewLine) }
    $words = @()
    foreach ($line in $result) {
        if ($line -match '^0x341871[0-9a-f]{2}\s*:\s*(.*)$') {
            $words += ($Matches[1].Trim() -split '\s+') | ForEach-Object { [Convert]::ToUInt32($_, 16) }
        }
    }
    if ($words.Count -ne 13) { throw 'Unexpected INA telemetry output.' }
    if ($words[0] -ne 0x494E4134) { throw 'Start the INA RAM diagnostic with .\run-handoff.ps1 -InaDiag.' }
    if ($words[1] -ne 0) {
        throw ('INA status 0x{0:X4}, manufacturer 0x{1:X4}, device 0x{2:X4}. E001=supply bank, E002=bus idle, E003=ID read, E004=unexpected ID, E005=config read, E006–E008=channel read.' -f $words[1],$words[3],$words[4])
    }
    $sequence = $words[2]
    if (($sequence -band 1) -or $sequence -ne $words[12] -or $sequence -eq $lastSequence) {
        if (++$retry -ge 12) { throw 'No fresh INA reading.' }
        Start-Sleep -Milliseconds 300
        continue
    }
    $retry = 0
    $lastSequence = $sequence
    if (!$Once) { Clear-Host }
    'INA4235  I2C 0x40 | {0:HH:mm:ss} | sample {1} | device 0x{2:X4}' -f (Get-Date),($sequence / 2),$words[4]
    '{0,-5} {1,8} {2,10} {3,12} {4,12}' -f 'Rail','Bus (V)','Raw shunt','Shunt (mV)','Current (mA)'
    for ($i = 0; $i -lt $rails.Count; $i++) {
        $raw = [int]$words[6 + 2 * $i]
        if ($raw -ge 32768) { $raw -= 65536 }
        $shuntLsbMv = 0.0025
        if ($words[5] -band (1 -shl $i)) { $shuntLsbMv = 0.000625 }
        $shuntMv = $raw * $shuntLsbMv
        '{0,-5} {1,8:F3} {2,10} {3,12:F4} {4,12:F2}' -f $rails[$i],($words[7 + 2 * $i] * 0.0016),$raw,$shuntMv,($shuntMv / $shuntOhms[$i])
    }
    if ($Once) { return }
    Start-Sleep -Milliseconds 400
} while ($true)
