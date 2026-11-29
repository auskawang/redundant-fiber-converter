param(
    [switch]$BuildOnly, [switch]$InternalLoopback,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)

$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\..\run-handoff.ps1" -EthPower -EthSpiProbe -EthSpiReadOnly -EthSpiProof `
    -EthSpiCoreInit -EthSfpLink -EthSfpLoopback:$InternalLoopback -BuildOnly:$BuildOnly -CubeIdeRoot $CubeIdeRoot
if ($BuildOnly) { return }

$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
$reason = @{
    2 = 'PASS, both optical PCS links synchronized'
    3 = 'GPIO supply readiness failed'
    4 = 'Switch strapping read or SerDes mux configuration failed'
    5 = 'SerDes or PCS setup failed'
    6 = 'SFP load-switch fault'
    7 = 'Module absent or transmitter fault'
    8 = 'Timed out waiting for both optical links'
    9 = 'PCS status read or SerDes receiver reset failed'
    10 = 'SPI identity check or switch-core initialization failed'
    11 = 'Ethernet power sequence failed'
    12 = 'PASS, both lanes synchronized in local SerDes loopback'
    13 = 'At least one local SerDes loopback did not synchronize'
}
$timer = [Diagnostics.Stopwatch]::StartNew()
while ($timer.Elapsed.TotalSeconds -lt 30) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 0x34187600 92
    if ($LASTEXITCODE -ne 0) { throw ($output -join [Environment]::NewLine) }
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x341876[0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($word in ($Matches[1].Trim() -split '\s+')) {
                [Convert]::ToUInt32($word, 16)
            }
        }
    })
    if ($words.Count -ne 23) { throw 'Unexpected SWD log length.' }
    if ($words[0] -eq 0x53464C4B -and $words[1] -ge 2) {
        $result = [int]$words[1]
        "SFP link test | $($reason[$result]) | strapping=0x{0:X8}" -f $words[2]
        if ($result -eq 5) { "Setup stopped on lane $($words[3]). Last write address 0x{0:X8}, readback 0x{1:X8}." -f $words[10], $words[12] }
        for ($lane = 0; $lane -lt 2; $lane++) {
            $slot = 4 + 3 * $lane
            $pcs = $words[$slot + 1]
            $pins = $words[$slot + 2]
            if ($InternalLoopback) { continue }
            if (($pins -shr 31) -eq 0) {
                "SFP$lane / DEV$($lane + 5) | SerDes=0x{0:X8} | optical status unavailable" -f $words[$slot]
                continue
            }
            "SFP$lane / DEV$($lane + 5) | SerDes=0x{0:X8} PCS=0x{1:X8} | Sync={2} Link={3} | MOD_ABS={4} TX_FAULT={5} LOS={6} FLT_N={7}" -f
                $words[$slot], $pcs, ($pcs -band 1), (($pcs -shr 4) -band 1),
                ($pins -band 1), (($pins -shr 1) -band 1), (($pins -shr 2) -band 1), (($pins -shr 3) -band 1)
        }
        if ($result -in 8,12,13) {
            for ($lane = 0; $lane -lt 2; $lane++) {
                $slot = 13 + 4 * $lane
                "SFP$lane | Live SerDes=0x{0:X8} DEV_CLOCK=0x{1:X8} PCS_CFG=0x{2:X8} | SerDes loopback PCS=0x{3:X8} | PCS TBI loopback=0x{4:X8}" -f
                    $words[$slot], $words[$slot + 1], $words[$slot + 2], $words[$slot + 3], $words[21 + $lane]
            }
        }
        if ($result -notin 2,12) { throw $reason[$result] }
        return
    }
    Start-Sleep -Milliseconds 250
}
throw 'Timed out waiting for the SFP link diagnostic.'
