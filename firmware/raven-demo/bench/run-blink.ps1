param([string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\..\build.ps1" -CubeIdeRoot $CubeIdeRoot
$cli = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter STM32_Programmer_CLI.exe |
    Select-Object -First 1
if (!$cli) { throw 'STM32CubeProgrammer CLI was not found.' }

$image = Join-Path $PSScriptRoot 'build\blink.bin'
$entry = [BitConverter]::ToUInt32([IO.File]::ReadAllBytes($image), 4)
$programCounter = 'PC=0x{0:X8}' -f ($entry -band [uint32]4294967294)
& $cli.FullName -c port=SWD mode=HOTPLUG freq=100 -halt -d $image 0x34180400 -v -coreReg $programCounter -run
if ($LASTEXITCODE -ne 0) { throw 'Blink RAM launch failed.' }