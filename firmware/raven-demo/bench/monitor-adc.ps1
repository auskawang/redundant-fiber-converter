param(
    [ValidateRange(1.1,1.89)][double]$ReferenceV = 1.796,
    [switch]$Once,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI was not found.' }

$names = @(
    '3V3', '1V8', '1V15', '5V USB', '12V eFuse', '1V15 ETH SW'
    '1V15 ETH SW VDD AL PHY', '1V15 ETH SW VDD AL SD', '1V15 ETH SW VDD PLL'
    '3V3 ETH SW Load Switch', '3V3 ETH SW VDD AH PHY', '3V3 ETH SW VDD AH SD'
)
$pins = @('PA1','PA0','PB10','PA9','PA10','PA11','PA12','PA2','PF6','PF3','PF4','PA5')
$channels = @('ADC1/1','ADC1/0','ADC1/8','ADC1/10','ADC1/11','ADC1/12','ADC1/13','ADC1/14','ADC1/15','ADC1/16','ADC1/18','ADC2/18')
# Voltage-sense dividers in schematic Rev 1.0, sheets 7–11 and 18.
# Ratios are (top + bottom) / bottom, in the same order as the scan.
$railScale = @(2.8, 2.0, 1.1, 11.0, 11.0, 1.1, 1.1, 1.1, 1.1, 2.8, 2.8, 2.8)
$lastSequence = -1
$retry = 0
do {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187000 68 -r32 0x34187010 4
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @()
    foreach ($line in $output) {
        if ($line -match '^0x341870[0-9A-Fa-f]{2}\s*:\s*(.*)$') {
            $words += ($Matches[1].Trim() -split '\s+') | ForEach-Object { [Convert]::ToUInt32($_, 16) }
        }
    }
    if ($words.Count -ne 18) { throw 'Unexpected ADC telemetry output.' }
    if ($words[2] -ne 0x41444353) { throw 'The running image is not the voltage-sense scanner. Run .\run-handoff.ps1 -AdcScan first.' }
    if ($words[0] -ne 1) { throw ('ADC scanner status 0x{0:X}. Start run-handoff.ps1 -AdcScan in development boot.' -f $words[0]) }
    $sequence = $words[4]
    if (($sequence -band 1) -or ($sequence -ne $words[17]) -or $sequence -eq 0 -or $sequence -eq $lastSequence) {
        if (++$retry -ge 12) { throw 'No fresh ADC sweep received.' }
        continue
    }
    $retry = 0
    $lastSequence = $sequence
    if (!$Once) { Clear-Host }
    'Voltage-sense ADC | {0:HH:mm:ss} | sweep {1} | VREF+ {2:F3} V' -f (Get-Date), ($sequence / 2), $ReferenceV
    '{0,-25} {1,-5} {2,-8} {3,6} {4,10} {5,10}' -f 'Sense rail', 'Pin', 'ADC', 'Counts', 'ADC pin V', 'Est rail V'
    for ($i = 0; $i -lt $names.Count; $i++) {
        $raw = $words[5 + $i]
        $pinVoltage = $raw * $ReferenceV / 255
        $railVoltage = '{0:F3}' -f ($pinVoltage * $railScale[$i])
        if ($raw -eq 255) { $railVoltage = '>=' + $railVoltage }
        '{0,-25} {1,-5} {2,-8} {3,6} {4,10:F3} {5,10}' -f $names[$i], $pins[$i], $channels[$i], $raw, $pinVoltage, $railVoltage
    }
    if ($words[3] -eq 0) { 'VREFINT: disabled or zero' } else {
         'VREFINT: {0} counts  {1:F3} V' -f $words[3], ($words[3] * $ReferenceV / 255)
    }
    if ($Once) { return }
    Start-Sleep -Milliseconds 400
} while ($true)
