param(
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE',
    [ValidateRange(1,60)][int]$BaselineSeconds = 10
)
$ErrorActionPreference = 'Stop'
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI was not found.' }

function Read-Word([string]$address) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -r32 $address 4
    if ($LASTEXITCODE) { throw ($output -join [Environment]::NewLine) }
    foreach ($line in $output) {
        if ($line -match ('^\s*' + $address + '\s*:\s*([\da-f]{8})\b')) {
            return [Convert]::ToUInt32($Matches[1], 16)
        }
    }
    throw "Could not read $address."
}

function Write-State([int]$state) {
    $output = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -w32 0x341877EC $state
    if ($LASTEXITCODE) { throw ($output -join [Environment]::NewLine) }
    if ((Read-Word '0x341877EC') -ne $state) { throw "Test state $state did not verify." }
}

if ((Read-Word '0x34187704') -ne 2 -or (Read-Word '0x341877EC') -ne 1 -or
    (Read-Word '0x34187760') -ne 2) {
    throw 'Connect ST-LINK to a fresh RAVEN2 scripted image with SFP0 active.'
}
$markerSocket = [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Parse('192.168.50.10'), 0))
function Send-Marker([string]$label) {
    $payload = [Text.Encoding]::ASCII.GetBytes("RAVEN-FRER $label")
    [void]$markerSocket.Send($payload, $payload.Length, '192.168.50.11', 5003)
    Write-Host $label
}
try {
    Start-Sleep -Seconds $BaselineSeconds
    $before = Read-Word '0x3418792C'
    Send-Marker 'WARNING_REQUEST'
    Write-State 2
    Send-Marker 'WARNING_WRITE_VERIFIED'

    $deadline = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 250
        $discarded = (Read-Word '0x3418792C') - $before
        if ($deadline.Elapsed.TotalSeconds -ge 15) {
            throw 'Trip skipped because RAVEN2 did not confirm replication.'
        }
    } until ($discarded -ge 100)
    Send-Marker 'REPLICATION_OBSERVED'

    Start-Sleep -Seconds 2
    Send-Marker 'TRIP_REQUEST'
    Write-State 3
    Send-Marker 'TRIP_WRITE_VERIFIED'

    $deadline.Restart()
    do {
        Start-Sleep -Milliseconds 250
        $active = Read-Word '0x34187760'
        if ($deadline.Elapsed.TotalSeconds -ge 15) {
            throw 'RAVEN2 did not install SFP1. Save the running monitor output.'
        }
    } until ($active -eq 3)
    Send-Marker 'RAVEN2_SFP1_OBSERVED'
} finally {
    $markerSocket.Dispose()
}
