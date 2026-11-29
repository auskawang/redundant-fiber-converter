param([string]$CubeIdeRoot = 'C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE')

$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\..\build.ps1" -CubeIdeRoot $CubeIdeRoot

$plugins = "$CubeIdeRoot\plugins"
$gdb = Get-ChildItem -LiteralPath $plugins -Recurse -Filter arm-none-eabi-gdb.exe | Select-Object -First 1
$server = Get-ChildItem -LiteralPath $plugins -Recurse -Filter ST-LINK_gdbserver.exe | Select-Object -First 1
$programmer = Get-ChildItem -LiteralPath $plugins -Recurse -Filter STM32_Programmer_CLI.exe | Select-Object -First 1
if (!$gdb -or !$server -or !$programmer) { throw "STM32 debug tools were not found under $plugins." }

Push-Location -LiteralPath (Join-Path $PSScriptRoot "..")
try {
    $serverOptions = @{
        FilePath = $server.FullName
        ArgumentList = '-d -g -p 61234 --frequency 50 -v -cp "{0}"' -f $programmer.DirectoryName
        WindowStyle = 'Hidden'
        RedirectStandardOutput = 'build/gdb-server.log'
        RedirectStandardError = 'build/gdb-server-errors.log'
        PassThru = $true
    }
    $debugServer = Start-Process @serverOptions
    try {
        & $gdb.FullName -nx -q -x load.gdb build/blink.elf
    } finally {
        if (!$debugServer.HasExited) { Stop-Process -InputObject $debugServer }
    }
} finally {
    Pop-Location
}
