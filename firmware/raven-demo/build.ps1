param([string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
$compiler = Get-ChildItem -LiteralPath "$CubeIdeRoot\plugins" -Recurse -Filter arm-none-eabi-gcc.exe |
    Select-Object -First 1
if (!$compiler) { throw "STM32 Arm GCC was not found under $CubeIdeRoot." }

Push-Location -LiteralPath $PSScriptRoot
try {
    New-Item -Path build -ItemType Directory -Force | Out-Null
    $compilerArgs = @(
        '-mcpu=cortex-m55', '-mthumb', '-mfloat-abi=soft', '-std=c11', '-g3', '-Og'
        '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-ffunction-sections', '-fdata-sections'
        '-nostdlib', '-Wl,--gc-sections,-Map=build/blink.map', '-T', 'ram.ld'
        'startup.S', 'main.c', '-o', 'build/blink.elf'
    )
    & $compiler.FullName @compilerArgs
    if ($LASTEXITCODE -ne 0) { throw 'Firmware build failed.' }
    & "$($compiler.DirectoryName)\arm-none-eabi-objcopy.exe" -O binary build/blink.elf build/blink.bin
    if ($LASTEXITCODE -ne 0) { throw 'Binary generation failed.' }
} finally {
    Pop-Location
}
