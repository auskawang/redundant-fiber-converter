function Show-SfpTelemetry([uint32[]]$Words, [int]$CageIndex, [double]$ReferenceV) {
    $adcLabel = @('PG15 / ADC2_IN7', 'PB11 / ADC2_IN4')[$CageIndex]
    if ($Words[6] -ne 1) {
        Write-Warning ('Board temperature ADC failed, status 0x{0:X4}.' -f $Words[6])
    } else {
        $sensorV = $Words[7] * $ReferenceV / 255.0
        if ($Words[7] -eq 255 -or $sensorV -lt 0.09) {
            Write-Warning ('TMP235 {0} reads {1} counts ({2:F3} V), outside the usable range. Check sensor power and output.' -f
                $adcLabel, $Words[7], $sensorV)
        } else {
            'Board TMP235 {0} | {1:F1} C | {2:F3} V | {3} counts' -f
                $adcLabel, (($sensorV - 0.5) / 0.01), $sensorV, $Words[7]
        }
    }

    $status = $Words[8]
    if ($status -eq 7) {
        Write-Warning 'STM32 VDDIO4 supply monitor did not report ready. I2C pins were left untouched.'
        return
    }
    if ($status -ge 2) {
        $scl = if ($Words[61] -band 1) { 'HIGH' } else { 'LOW' }
        $sda = if ($Words[61] -band 2) { 'HIGH' } else { 'LOW' }
        "I2C idle with cage powered | SCL=$scl | SDA=$sda"
        if ($status -lt 4) {
            $sclPin = @(14,10)[$CageIndex]
            $sdaPin = $sclPin + 1
            $inputScl = ($Words[63] -shr $sclPin) -band 1
            $inputSda = ($Words[63] -shr $sdaPin) -band 1
            'I2C GPIO readback | input mode SCL/SDA={0}/{1} | RCC_AHB4ENR=0x{2:X8} MODER=0x{3:X8} OTYPER=0x{4:X8} ODR=0x{5:X8}' -f
                $inputScl,$inputSda,$Words[62],$Words[64],$Words[65],$Words[66]
            if ($inputScl -eq 0 -or $inputSda -eq 0) {
                'I2C input weak-pull test | pull-up SCL/SDA={0}/{1} | pull-down SCL/SDA={2}/{3}' -f
                    (($Words[67] -shr $sclPin) -band 1), (($Words[67] -shr $sdaPin) -band 1),
                    (($Words[68] -shr $sclPin) -band 1), (($Words[68] -shr $sdaPin) -band 1)
            }
        }
    }
    if ($status -lt 4) {
        $message = @{
            1 = 'Module absent.'
            2 = 'SCL or SDA held low. Check cage pull-ups and routing.'
            3 = 'SFP 0x50 ID transaction failed. Check the STM-side routing and module ACK.'
        }[[int]$status]
        Write-Warning $message
        return
    }

    $bytes = [byte[]]::new(208)
    [Buffer]::BlockCopy($Words, 36, $bytes, 0, $bytes.Length)
    $id = [byte[]]($bytes[0..95])
    $sum1 = ($id[0..62] | Measure-Object -Sum).Sum
    $sum2 = ($id[64..94] | Measure-Object -Sum).Sum
    if (($sum1 -band 255) -ne $id[63] -or ($sum2 -band 255) -ne $id[95]) {
        Write-Warning 'SFP ID page checksum failed.'
        return
    }
    $vendor = [Text.Encoding]::ASCII.GetString($id, 20, 16).Trim([char[]]@(0,32))
    $part = [Text.Encoding]::ASCII.GetString($id, 40, 16).Trim([char[]]@(0,32))
    $serial = [Text.Encoding]::ASCII.GetString($id, 68, 16).Trim([char[]]@(0,32))
    'Module {0} {1} | Serial {2} | DDM capabilities 0x{3:X2}' -f $vendor, $part, $serial, $id[92]
    if ($status -ne 6) {
        $message = if ($status -eq 5) { 'SFP 0x51 diagnostics transaction failed.' }
                   elseif ($id[92] -band 4) { 'Module requires a legacy address-change sequence for DDM.' }
                   else { 'Module does not advertise DDM.' }
        Write-Warning $message
        return
    }

    $ddm = [byte[]]($bytes[96..206])
    if ($ddm[110] -band 1) { Write-Warning 'Module reports DDM data not ready.'; return }
    $raw = @(for ($i = 96; $i -lt 106; $i += 2) {
        ([int]$ddm[$i] -shl 8) -bor $ddm[$i + 1]
    })
    $values = [double[]]$raw
    if ($values[0] -ge 32768) { $values[0] -= 65536 }

    if ($id[92] -band 0x10) {
        $sum = ($ddm[0..94] | Measure-Object -Sum).Sum
        if (($sum -band 255) -ne $ddm[95]) { Write-Warning 'SFP calibration checksum failed.'; return }
        $slopes = 84,88,76,80
        for ($i = 0; $i -lt 4; $i++) {
            $j = $slopes[$i]
            $slope = (([int]$ddm[$j] -shl 8) -bor $ddm[$j + 1]) / 256.0
            $offset = ([int]$ddm[$j + 2] -shl 8) -bor $ddm[$j + 3]
            if ($offset -ge 32768) { $offset -= 65536 }
            $values[$i] = $values[$i] * $slope + $offset
        }
        $rx = 0.0
        for ($j = 56; $j -le 72; $j += 4) {
            $littleEndian = [byte[]]($ddm[($j + 3)..$j])
            $rx = $rx * $raw[4] + [BitConverter]::ToSingle($littleEndian, 0)
        }
    } elseif ($id[92] -band 0x20) {
        $rx = $values[4] / 10.0
    } else {
        Write-Warning ('Unknown calibration mode. Raw DDM words {0}' -f ($raw -join ', '))
        return
    }
    $rxKind = if ($id[92] -band 8) { 'average' } else { 'OMA' }
    'Module DDM | {0:F2} C | Vcc {1:F4} V | TX bias {2:F3} mA | TX {3:F1} uW | RX {4:F1} uW ({5})' -f
        ($values[0] / 256.0), ($values[1] / 10000.0), ($values[2] / 500.0), ($values[3] / 10.0), $rx, $rxKind
}

