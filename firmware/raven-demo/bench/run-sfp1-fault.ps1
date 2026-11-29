param([string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI was not found.' }

& "$PSScriptRoot\..\run-handoff.ps1" -Sfp1SwitchTest -CubeIdeRoot $CubeIdeRoot
$timer = [Diagnostics.Stopwatch]::StartNew()
while ($timer.Elapsed.TotalSeconds -lt 45) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187100 24
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x341871[0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($word in ($Matches[1].Trim() -split '\s+')) {
                [Convert]::ToUInt32($word, 16)
            }
        }
    })
    if ($words.Count -ne 6) { throw 'Unexpected SWD log length.' }
    if ($words[0] -eq 0x53465031) {
        if ($words[1] -eq 3) { throw 'SFP1 test stopped because a GPIO supply was unavailable.' }
        if ($words[1] -eq 2) {
            "SFP1 FLT_N at PP15: before enable=$($words[2]), first sample=$($words[3]), before disable=$($words[4]), low observed while enabled=$($words[5])"
            if ($words[2] -ne 1 -or $words[5] -ne 0) {
                throw 'SFP1 FLT_N was low during the test. The enable has been turned off.'
            }
            'PASS: SFP1 FLT_N was high at every sampled point.'
            return
        }
    }
    Start-Sleep -Milliseconds 400
}
throw 'Timed out waiting for the SFP1 diagnostic.'
