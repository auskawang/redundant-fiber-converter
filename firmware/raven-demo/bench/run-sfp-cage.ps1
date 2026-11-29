param(
    [Parameter(Mandatory)][ValidateSet(0,1)][int]$Cage,
    [switch]$BuildOnly, [switch]$Telemetry, [switch]$PowerProbe, [ValidateRange(1.0,3.6)][double]$Vref = 1.796,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
if ($PowerProbe -and !$BuildOnly) { "SFP$Cage power probe starting. Get the meter ready." }
& "$PSScriptRoot\..\run-handoff.ps1" -SfpCage $Cage -SfpTelemetry:$Telemetry -SfpPowerProbe:$PowerProbe -BuildOnly:$BuildOnly -CubeIdeRoot $CubeIdeRoot
if ($BuildOnly) { return }

$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1

. "$PSScriptRoot\sfp-telemetry-format.ps1"
$readBytes = if ($Telemetry) { 276 } else { 24 }
$timer = [Diagnostics.Stopwatch]::StartNew()
$timeout = if ($PowerProbe) { 180 } else { 45 }
$enableAnnounced = $false
while ($timer.Elapsed.TotalSeconds -lt $timeout) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187100 $readBytes
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x34187[12][0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($word in ($Matches[1].Trim() -split '\s+')) {
                [Convert]::ToUInt32($word, 16)
            }
        }
    })
    if ($words.Count -ne ($readBytes / 4)) { throw 'Unexpected SWD log length.' }
    if ($words[0] -eq (0x53464330 + $Cage)) {
        switch ($words[1]) {
            7 {
                if ($PowerProbe -and !$enableAnnounced) {
                    "SFP$Cage enable asserted. Probe the board now."
                    $enableAnnounced = $true
                }
            }
            2 {
                "SFP$Cage load switch FLT_N stayed high. MOD_ABS=$($words[3]) LOS=$($words[4]) TX_FAULT=$($words[5]). Cage power is off."
                if ($Telemetry) { Show-SfpTelemetry $words $Cage $Vref }
                return
            }
            3 { throw 'GPIO supply readiness check failed. Both cage enables are low.' }
            4 { throw 'Load-switch FLT_N was low before enable. Both cage enables are low.' }
            5 { throw 'Load-switch FLT_N asserted during the test. Cage power was shut off.' }
        }
    }
    Start-Sleep -Milliseconds 400
}
throw 'Timed out waiting for a fresh SFP cage log.'
