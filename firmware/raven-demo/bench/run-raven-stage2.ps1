param(
    [Parameter(Mandatory)][ValidateSet(1,2)][int]$Board,
    [switch]$MonitorOnly, [switch]$Once, [switch]$BuildOnly,
    [ValidateSet('Block','SFP0','SFP1','Auto')][string]$SetData,
    [string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE'
)
$ErrorActionPreference = 'Stop'
if ($MonitorOnly -and $BuildOnly) { throw 'Select monitor or build mode.' }
if ($SetData -and !$MonitorOnly) { throw '-SetData requires -MonitorOnly.' }
if (!$MonitorOnly) {
    & "$PSScriptRoot\..\run-handoff.ps1" -RavenBridge $Board -RavenStage2 -BuildOnly:$BuildOnly -CubeIdeRoot $CubeIdeRoot
}
if ($BuildOnly) { return }

$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI not found.' }

function Read-RavenSnapshot {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $cli.FullName
    $info.Arguments = '-c port=SWD mode=HOTPLUG freq=100 -r32 0x34187500 60 -r32 0x34187600 140 -r32 0x34187700 236 -r32 0x34187800 256 -r32 0x34187900 48'
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(8000)) {
            $process.Kill()
            throw 'ST-LINK snapshot timed out after 8 seconds. Check board power and the probe connection.'
        }
        if ($process.ExitCode -ne 0) { throw ($stdout.Result + $stderr.Result) }
        $stdout.Result -split '\r?\n'
    } finally {
        $process.Dispose()
    }
}
Write-Host "Reading RAVEN$Board via ST-LINK..."
$startup = [Diagnostics.Stopwatch]::StartNew()
$sent = $false
$routes = @('unknown', 'blocked', 'SFP0', 'SFP1')
while ($true) {
    $output = Read-RavenSnapshot
    $words = @(foreach ($line in $output) {
        if ($line -match '^\s*0x34187[56789][0-9A-Fa-f]{2}\s*:\s*((?:[0-9A-Fa-f]{8}(?:\s+|$))+)') {
            foreach ($hex in ($Matches[1].Trim() -split '\s+')) { [Convert]::ToUInt32($hex, 16) }
        }
    })
    if ($words.Count -ne 185) { throw 'Unexpected Stage 2 SWD log length.' }
    $frame = $words[0..14]
    $optical = $words[15..49]
    $management = $words[50..108]
    if ($management[0] -eq 0x52415632 -and $management[1] -ne $Board) {
        throw "The running image identifies itself as RAVEN$($management[1])."
    }
    if ($optical[0] -eq 0x53464C4B -and $optical[1] -gt 2) {
        throw ('Optical startup failed with status {0}, last switch register 0x{1:X8}.' -f $optical[1], $optical[10])
    }
    if ($frame[0] -eq 0x52474D46 -and $frame[1] -gt 1) {
        throw ('Forwarding startup failed with status {0}, last switch register 0x{1:X8}.' -f $frame[1], $frame[14])
    }
    if ($management[0] -eq 0x52415632 -and $frame[0] -eq 0x52474D46 -and $frame[1] -eq 1 -and $management[2]) {
        $domAvailable = $management[22] -eq 0x52415635
        $automatic = $domAvailable -or $management[22] -eq 0x52415634
        $manual = $automatic -or $management[22] -eq 0x52415633
        $route = if ($manual) { $routes[$management[24]] } else { 'SFP0' }
        if ($SetData) {
            if ($SetData -eq 'Auto' -and !$automatic) { throw 'Reload the automatic failover SRAM image on both boards first.' }
            if (!$manual) { throw 'Reload the updated SRAM image before changing routes.' }
            if ($startup.Elapsed.TotalSeconds -gt 20) { throw 'Route command timed out. Check the monitor before continuing.' }
            if (!$management[23]) {
                if ($sent) {
                    if ($management[25] -eq 4) { throw 'Arming requires data on SFP0 and healthy bidirectional heartbeats on both lanes.' }
                    if ($management[25] -eq 5) { throw 'Automatic mode is already armed. Reload the SRAM image to reset the test.' }
                    if ($management[25] -eq 3) { throw "RAVEN$Board data route $route. Target needs healthy local and peer status and fresh bidirectional heartbeats." }
                    if ($management[25] -ne 1) { throw "RAVEN$Board switch register verification failed. Data route $route." }
                    if ($SetData -eq 'Auto') { "RAVEN$Board automatic failover armed" }
                    else { "RAVEN$Board verified data route $route" }
                    return
                }
                $request = @{ Block = 1; SFP0 = 2; SFP1 = 3; Auto = 4 }[$SetData]
                $writeOutput = & $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -w32 0x3418775C $request
                if ($LASTEXITCODE -ne 0) { throw ($writeOutput -join [Environment]::NewLine) }
                $sent = $true
            }
            Start-Sleep -Milliseconds 200
            continue
        }
        $report = & {
        if ($words[173] -eq 0x49533148 -and $words[182] -in 1,2,3) {
            "FRER trial setup $($words[182])/3 | receiver passed $($words[183]) | duplicates discarded $($words[184])"
            if ($words[182] -eq 3) {
                if ($management[58] -ne 0 -or $management[55] -ne 0 -or $management[56] -ne 0) {
                    $frerTx = @{ 0 = 'blocked'; 32 = 'SFP0'; 64 = 'SFP1'; 96 = 'SFP0 + SFP1' }[[int]$management[55]]
                    "FRER warning mode | active $route | transmitting $frerTx | mask write failures $($management[58])"
                } else {
                    "FRER VLAN 10 enabled | SFP0 TX bytes $($words[39]) | SFP1 TX bytes $($words[41]) | bidirectional"
                }
            }
        }
        if ($words[173] -ne 0x49533148 -or $words[182] -notin 1,2,3) {
            "RAVEN$Board ready | data VLAN 1 route $route | management VLANs 101 and 102"
        }
        if ($automatic) {
            $states = @('off', 'armed', 'blocked, waiting for peer', 'data active', 'fault')
            $make = if ($management[26] -eq 2) { 'pending' } else { "$($management[28]) ms" }
            $stateName = if ($management[26] -eq 2 -and $management[56]) { 'FRER overlap, waiting for peer' } else { $states[$management[26]] }
            if ($management[56]) {
                "Automatic failover $stateName | no programmed break | transition start $($management[56]) ms"
            } else {
                'Automatic failover {0,-25} | break {1,10} ms | make {2,13}' -f $stateName,$management[27],$make
            }
            if ($Board -eq 1 -and $management[33] -in 2,3) {
                'Startup chose SFP{0} at {1} ms | SFP0 pins=0x{2:X} PCS=0x{3:X8} RX={4} echo={5} peer flags=0x{6:X} RX age={7} ms echo age={8} ms' -f
                    ($management[33]-2),$management[34],$management[35],$management[36],$management[37],$management[38],$management[39],$management[40],$management[41]
            }
            if ($management[56] -and $management[57]) {
                "FRER handoff with no programmed route break | transition to standby-only $([long]$management[57] - $management[56]) ms"
            } elseif ($management[56]) {
                'FRER handoff pending | both transmit paths remain enabled'
            } elseif ($management[26] -eq 3 -and $management[27]) {
                "Local break-to-make $([long]$management[28] - $management[27]) ms"
            } elseif ($management[28] -and !$management[27]) {
                "Startup route installed at $($management[28]) ms since application start"
            }
            if ($Board -eq 2 -and $management[48] -eq 0x484f4631 -and $management[49] -in 2,3) {
                $install = if ($management[51]) { "$([long]$management[51] - $management[53]) ms" } else { 'waiting' }
                $ack = if ($management[52]) { "$([long]$management[52] - $management[51]) ms" } else { 'waiting' }
                "Peer handoff $($routes[$management[49]]) | proposal to install $install | install to ACK queued $ack"
            }
            if ($Board -eq 1 -and $management[48] -eq 0x484f4631 -and $management[27]) {
                $cause = @('unknown','RX power','link health','peer proposal')[$management[44]]
                $proposal = if ($management[45]) { "$([long]$management[45] - $management[27]) ms" } else { 'waiting' }
                $ack = if ($management[46]) { "$([long]$management[46] - $management[45]) ms" } else { 'waiting' }
                "Handoff cause $cause | destination $($routes[$management[47]]) | break to proposal $proposal | proposal to peer confirmation $ack"
            }
        }
        for ($lane = 0; $lane -lt 2; ++$lane) {
            $base = 4 + 9 * $lane
            $tx = $management[$base]
            $rx = $management[$base + 1]
            $echo = $management[$base + 3]
            $age = if ($rx) { [Math]::Max(0, [long]$management[2] - $management[$base + 4]) } else { $null }
            $echoAge = if ($echo) { [Math]::Max(0, [long]$management[2] - $management[$base + 8]) } else { $null }
            $recent = $rx -and $age -le 500 -and $echo -gt 0 -and $echoAge -le 500
            $pins = $optical[31 + $lane]
            $pcs = $optical[33 + $lane]
            $localHealthy = ($pins -band 15) -eq 8 -and $pcs -ne [uint32]::MaxValue -and ($pcs -band 17) -eq 17
            $remoteHealthy = $recent -and ($management[$base + 5] -band 63) -eq 56
            $ageLabel = if ($null -eq $age) { 'none' } else { "$age ms" }
            'SFP{0} VLAN {1} | local {2,-5} | TX {3,10} | RX {4,10} | echo {5,10} | last RX {6,13} | two-way {7,-5} | peer {8,-5}' -f
                $lane,(101 + $lane),$localHealthy,$tx,$rx,$echo,$ageLabel,([bool]$recent),([bool]$remoteHealthy)
            '    MOD_ABS={0} TX_FAULT={1} LOS={2} FLT_N={3} PCS=0x{4:X8}' -f
                ($pins -band 1),(($pins -shr 1) -band 1),(($pins -shr 2) -band 1),(($pins -shr 3) -band 1),$pcs
        }
        if ($domAvailable) {
            ''
            $domColumns = '{0,-17} {1,7} {2,7} {3,8} {4,8} {5,8} {6,8} {7,8} {8,6} {9,8}  {10}'
            $domColumns -f 'DOM','Temp C','Vcc V','Bias mA','TX uW','TX dBm','RX uW','RX dBm','Sample','Age ms','Status'
            $states = @('waiting', 'missing or power fault', 'I2C read failed', 'DOM unsupported or external calibration', 'module data not ready', 'valid')
            for ($index = 0; $index -lt 4; ++$index) {
                $slot = 109 + 6 * $index
                $label = if ($index -lt 2) { "Local RAVEN$Board" } else { "Peer RAVEN$(3 - $Board)" }
                $label = "$label SFP$($index % 2)"
                $sequence = $words[$slot]
                $age = [Math]::Max(0, [long]$management[2] - $words[$slot + 1])
                $status = $words[$slot + 2]
                if (!$sequence -or $age -gt 5000 -or $status -ne 5) {
                    $statusLabel = if (!$sequence) { 'waiting for sample' } elseif ($age -gt 5000) { 'stale' } else { $states[$status] }
                    $sampleLabel = if ($sequence) { $sequence } else { '-' }
                    $ageLabel = if ($sequence) { $age } else { '-' }
                    $domColumns -f $label,'-','-','-','-','-','-','-',$sampleLabel,$ageLabel,$statusLabel
                    continue
                }

                $raw = @(foreach ($word in $words[($slot + 3)..($slot + 5)]) {
                    [BitConverter]::GetBytes([uint32]$word)
                })
                $values = @(for ($byte = 0; $byte -lt 10; $byte += 2) {
                    ([int]$raw[$byte] -shl 8) -bor [int]$raw[$byte + 1]
                })
                $txDbm = if ($values[3]) { '{0:F2}' -f (10 * [Math]::Log10($values[3] / 10000.0)) } else { '< floor' }
                $rxDbm = if ($values[4]) { '{0:F2}' -f (10 * [Math]::Log10($values[4] / 10000.0)) } else { '< floor' }
                if ($values[0] -ge 32768) { $values[0] -= 65536 }
                $domColumns -f $label,('{0:F2}' -f ($values[0]/256)),('{0:F4}' -f ($values[1]/10000)),
                    ('{0:F3}' -f ($values[2]/500)),('{0:F1}' -f ($values[3]/10)),$txDbm,
                    ('{0:F1}' -f ($values[4]/10)),$rxDbm,$sequence,$age,'valid'
            }
        }
        if ($words[133] -in 0x53484431,0x53484432,0x53484433,0x53484434,0x53484435) {
            ''
            $shadowColumns = '{0,-10} {1,-12} {2,9} {3,10} {4,12} {5,-12} {6,10}'
            if ($words[133] -in 0x53484434,0x53484435) {
                $shadowColumns -f 'Shadow','RX state','Low reads','Below ms','DOM gap ms','Temp state','TMP235 C'
            }
            for ($lane = 0; $lane -lt 2; ++$lane) {
                $newShadow = $words[133] -ne 0x53484431
                $stride = if ($newShadow) { 13 } else { 10 }
                $base = 134 + $stride * $lane
                $flags = $words[$base]
                $power = if (!($flags -band 16)) { 'unavailable' } elseif ($flags -band 4) { 'would trip' } elseif ($flags -band 2) { 'pending' } elseif ($flags -band 1) { 'warning' } else { 'clear' }
                $temp = if (!$words[$base + 9]) { 'unavailable' } elseif ($flags -band 8) { 'would trip' } elseif ($words[$base + 3]) { 'pending' } elseif ($flags -band 32) { 'warning' } else { 'clear' }
                $boardTemp = if ($words[$base + 7]) { '{0:F1} C' -f (($words[$base + 6] * 1.796 / 255 - 0.5) / 0.01) } else { 'unavailable' }
                if ($words[133] -in 0x53484434,0x53484435) {
                    $goal = if ($words[133] -eq 0x53484435) { 5 } else { 3 }
                    $lowCount = [Math]::Min($goal, [int]$words[$base + 2])
                    $lowBits = ('1' * $lowCount).PadRight($goal, '0')
                    if (($flags -band 64) -and $power -eq 'would trip') { $power = 'tripped' }
                    $lowMs = if ($lowCount) { [Math]::Max(0, [long]$words[$base + 5] - $words[$base + 1]) } else { 0 }
                    $shadowColumns -f "Local SFP$lane",$power,$lowBits,$lowMs,$words[$base + 10],$temp,$boardTemp
                    continue
                } elseif ($words[133] -eq 0x53484433) {
                    "    SFP$lane DOM interval $($words[$base + 10]) ms"
                } elseif ($newShadow) {
                    $reason = @('none','invalid DOM read','DOM gap over 250 ms','RX rose above trip')[$words[$base + 11]]
                    $pendingMs = if (($flags -band 2) -and $words[$base + 1]) { [long]$words[$base + 5] - $words[$base + 1] } else { 0 }
                    "    SFP$lane DOM interval $($words[$base + 10]) ms | below trip $pendingMs ms | last cancellation $reason | gap cancellations $($words[$base + 12])"
                }
                "Local SFP$lane shadow | RX power $power | temperature $temp | board TMP235 $boardTemp"
            }
        }
        if ($words[161] -eq 0x46524552) {
            'FRER SPI preflight | failed read mask 0x{0:X2}' -f $words[162]
            $names = @('ANA STREAMACCESS','ANA STREAMTIDX','ANA SPLIT_MASK','ANA AGENCTRL',
                       'QSYS MISC_DROP_CFG','QSYS FRER_CFG','QSYS FRER_CFG_CMP[0]')
            for ($index = 0; $index -lt $names.Count; ++$index) {
                '  {0,-23} 0x{1:X8}' -f $names[$index],$words[163 + $index]
            }
            if ($words[172] -in 0x53545231,0x53545232) {
                $write = @('not attempted','verified','failed','row populated')[($words[170] -band 255)]
                $restore = @('not attempted','verified','failed')[($words[171] -band 255)]
                "FRER stream row 127 | write $write | restore $restore"
                if ($words[172] -eq 0x53545232) {
                    $recovery = @('not attempted','verified and restored','write/read failed','restore failed','enabled, skipped')
                    "FRER recovery | compound 127 $($recovery[$words[170] -shr 8]) | member 255 $($recovery[$words[171] -shr 8])"
                }
            }
        }
        if ($words[173] -in 0x49533146,0x49533147,0x49533148) {
            $stream = if ($words[182] -in 1,2,3) { 3 } else { 1 }
            "FRER classifier DEV0 -> ISDX $stream | setup $($words[174])/4 | matches $($words[175]) | IS1 width $($words[176])"
            if ($words[173] -eq 0x49533148) { "ISDX $stream green packets $($words[181])" }
            if ($words[173] -in 0x49533147,0x49533148 -and $words[174] -eq 2) {
                $phase = @('unknown','cache write','table write command','table read command','key/mask verify','action verify','IS1 initialization','SPI cache verify')[$words[177]]
                'FRER classifier stop | {0} | register 0x{1:X8} | expected 0x{2:X8} | read 0x{3:X8}' -f
                    $phase,$words[178],$words[179],$words[180]
            }
        }
        'STM32 ETH1 TX/RX errors {0}/{1} | rejected management frames {2} | RX ring unavailable {3}' -f $frame[8],$frame[6],$management[3],$management[54]
        }
        if (!$Once) { Clear-Host }
        $report
        if ($Once) { return }
    } elseif ($startup.Elapsed.TotalSeconds -gt 20) {
        throw 'No Stage 2 ready state. Check development boot and the SFP modules.'
    }
    Start-Sleep -Milliseconds 500
}
