function Format-InaRails($Words) {
    if ($Words[0] -ne 0x494e4134) { return 'INA telemetry unavailable in this image' }
    if ($Words[1]) { return ('INA error 0x{0:X}' -f $Words[1]) }
    $sequence = $Words[2]
    if (!$sequence -or ($sequence -band 1) -or $sequence -ne $Words[12]) { return }

    $rails = @('3V3', '1V8', '1V15')
    $shuntOhms = @(0.0025, 0.0025, 0.0025)
    'INA rails | {0:HH:mm:ss} | sample {1}' -f (Get-Date),($sequence / 2)
    '{0,-8} {1,9} {2,13} {3,12}' -f 'Rail','Bus (V)','Current (mA)','Power (mW)'
    for ($i = 0; $i -lt $rails.Count; ++$i) {
        $raw = [int]$Words[6 + 2 * $i]
        if ($raw -band 0x8000) { $raw -= 65536 }
        $shuntLsbMv = if ($Words[5] -band (1 -shl $i)) { 0.000625 } else { 0.0025 }
        $currentMa = $raw * $shuntLsbMv / $shuntOhms[$i]
        $busV = $Words[7 + 2 * $i] * 0.0016
        '{0,-8} {1,9:F3} {2,13:F2} {3,12:F2}' -f $rails[$i],$busV,$currentMa,($busV * $currentMa)
    }
}

function Format-AdcScan($Words) {
    if ($Words[2] -ne 0x41444353) { return 'Full ADC scan unavailable in this image' }
    if ($Words[0] -ne 1) { return ('ADC scan error 0x{0:X}' -f $Words[0]) }
    $sequence = $Words[4]
    if (!$sequence -or ($sequence -band 1) -or $sequence -ne $Words[17]) {
        return
    }
    $names = @('3V3','1V8','1V15','5V USB','12V eFuse','1V15 ETH SW','1V15 ETH AL PHY',
               '1V15 ETH AL SD','1V15 ETH PLL','3V3 ETH SW LS','3V3 ETH AH PHY','3V3 ETH AH SD')
    $pins = @('PA1','PA0','PB10','PA9','PA10','PA11','PA12','PA2','PF6','PF3','PF4','PA5')
    $channels = @('ADC1/1','ADC1/0','ADC1/8','ADC1/10','ADC1/11','ADC1/12',
                  'ADC1/13','ADC1/14','ADC1/15','ADC1/16','ADC1/18','ADC2/18')
    $scales = @(2.8,2,1.1,11,11,1.1,1.1,1.1,1.1,2.8,2.8,2.8)
    'ADC sweep {0} | VREF+ 1.796 V' -f ($sequence / 2)
    '{0,-18} {1,-5} {2,-8} {3,6} {4,9} {5,11}' -f 'Sense rail','Pin','ADC','Counts','ADC pin V','Est rail V'
    for ($i = 0; $i -lt $names.Count; ++$i) {
        $raw = $Words[5 + $i]
        $pinVolts = $raw * 1.796 / 255
        $railVolts = '{0:F3}' -f ($pinVolts * $scales[$i])
        if ($raw -eq 255) { $railVolts = ">= $railVolts" }
        '{0,-18} {1,-5} {2,-8} {3,6} {4,9:F3} {5,11}' -f $names[$i],$pins[$i],$channels[$i],$raw,$pinVolts,$railVolts
    }
}

