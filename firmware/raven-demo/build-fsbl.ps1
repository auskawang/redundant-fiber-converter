param([string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\build.ps1" -CubeIdeRoot $CubeIdeRoot

$signer = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_SigningTool_CLI.exe |
    Select-Object -First 1
if (!$signer) { throw 'STM32 SigningTool CLI was not found.' }

$inputImage = Join-Path $PSScriptRoot 'build\blink.bin'
$outputImage = Join-Path $PSScriptRoot 'build\blink-fsbl.bin'
$payload = [IO.File]::ReadAllBytes($inputImage)
$entry = [BitConverter]::ToUInt32($payload, 4)
if (($entry -band 1) -eq 0 -or $entry -lt 0x34180401 -or $entry -ge (0x34180400 + $payload.Length)) {
    throw 'The reset vector must point to a Thumb entry inside the linked RAM payload.'
}
$entryAddress = '0x{0:X8}' -f $entry
$signingArgs = @(
    '-bin', $inputImage, '-nk', '-iv', '0x00000000', '-of', '0x80000000'
    '-la', '0x34180000', '-ep', $entryAddress, '-t', 'fsbl', '-hv', '2.3'
    '-align', '-o', $outputImage, '-dump', $outputImage
)
'y' | & $signer.FullName @signingArgs
if ($LASTEXITCODE -ne 0) { throw 'FSBL packaging failed.' }

$image = [IO.File]::ReadAllBytes($outputImage)
if ($image.Length -lt (0x400 + $payload.Length) -or $image.Length -gt 0x40000) {
    throw 'The packaged FSBL does not fit the primary NOR slot or is missing its payload.'
}
for ($index = 0; $index -lt $payload.Length; $index++) {
    if ($image[0x400 + $index] -ne $payload[$index]) {
        throw 'The packaged payload differs from the RAM blink binary.'
    }
}
Write-Output "Verified FSBL payload at image offset 0x400: $outputImage"
