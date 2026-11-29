param([string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
$d = $PSScriptRoot
& "$d\run-handoff.ps1" -FromNor -BuildOnly -CubeIdeRoot $CubeIdeRoot
$signer = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_SigningTool_CLI.exe | Select-Object -First 1
if (!$signer) { throw 'STM32 SigningTool was not found.' }
$inputImage = Join-Path $d 'build\handoff.bin'
$outputImage = Join-Path $d 'build\handoff-fsbl.bin'
if (!(Test-Path -LiteralPath $outputImage)) {
    $original = [IO.File]::ReadAllBytes($inputImage)
    $entry = '0x{0:X8}' -f [BitConverter]::ToUInt32($original, 4)
    'y' | & $signer.FullName -bin $inputImage -nk -iv 0x00000000 -of 0x80000000 -la 0x34180000 -ep $entry -t fsbl -hv 2.3 -align -o $outputImage
    if ($LASTEXITCODE -ne 0) { throw 'Bootloader packaging failed.' }
}
$source = [IO.File]::ReadAllBytes($inputImage)
$packaged = [IO.File]::ReadAllBytes($outputImage)
if ($packaged.Length -ne (1024 + $source.Length) -or $packaged.Length -gt 4096) { throw 'Unexpected FSBL size.' }
for ($i = 0; $i -lt $source.Length; $i++) {
    if ($source[$i] -ne $packaged[1024 + $i]) { throw 'Existing packaged FSBL differs from the build.' }
}
& "$d\program-nor.ps1" -Backup -Program -CubeIdeRoot $CubeIdeRoot
& "$d\program-nor.ps1" -PrimaryLoader -Program -CubeIdeRoot $CubeIdeRoot
