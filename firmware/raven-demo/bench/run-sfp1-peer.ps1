param(
    [switch]$MonitorOnly,
    [switch]$Once,
    [switch]$BuildOnly,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
if ($MonitorOnly -and $BuildOnly) { throw 'Select monitor or build mode.' }
if (!$MonitorOnly) {
    & "$PSScriptRoot\..\run-handoff.ps1" -Sfp1Peer -BuildOnly:$BuildOnly -CubeIdeRoot $CubeIdeRoot
}
if ($BuildOnly) { return }

. "$PSScriptRoot\sfp-telemetry-format.ps1"
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI not found.' }

$startup = [Diagnostics.Stopwatch]::StartNew()
$previous = 0
while ($true) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187600 36 -r32 0x34187900 280
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x34187[69Aa][0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex, 16) }
        }
    })
    if ($words.Count -ne 79) { throw 'Unexpected SFP1 peer log length.' }
    if ($words[0] -eq 0x53464C4B -and $words[1] -gt 2) {
        $reason = @{
            3='GPIO supplies unavailable'; 4='switch strapping or mux setup failed'
            5='SerDes or PCS setup failed'; 6='load switch fault'
            7='module absent or TX fault'; 9='receiver reset failed'
            10='switch identity or core setup failed'; 11='Ethernet rail sequence failed'
        }[[int]$words[1]]
        throw ('SFP1 peer test stopped ({0}): {1}. Pin status 0x{2:X}.' -f $words[1], $reason, $words[6])
    }

    $sequence = $words[9]
    if ($words[0] -eq 0x53464C4B -and $words[1] -eq 2 -and
        $sequence -ne 0 -and $sequence -ne $previous -and
        !($sequence -band 1) -and $sequence -eq $words[78]) {
        $previous = $sequence
        $pins = $words[6]
        $pcs = $words[5]
        if (!$Once) { Clear-Host }
        'SFP1 / DEV6 | {0:HH:mm:ss} | SerDes 0x{1:X8} | PCS 0x{2:X8}' -f (Get-Date),$words[7],$pcs
        'MOD_ABS={0} TX_FAULT={1} LOS={2} FLT_N={3}' -f
            ($pins -band 1),(($pins -shr 1) -band 1),(($pins -shr 2) -band 1),(($pins -shr 3) -band 1)
        if ($pcs -eq [uint32]::MaxValue) {
            'PCS status read failed.'
        } else {
            'Sync={0} Link={1}' -f ($pcs -band 1),(($pcs -shr 4) -band 1)
        }
        Show-SfpTelemetry ($words[9..78]) 1 1.796
        if ($Once) { return }
    }
    if ($previous -eq 0 -and $startup.Elapsed.TotalSeconds -gt 20) {
        throw 'No complete SFP1 peer sample. Confirm this SRAM image is running and the module is seated.'
    }
    Start-Sleep -Milliseconds 400
}
