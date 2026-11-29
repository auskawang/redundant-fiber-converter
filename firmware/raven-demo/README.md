# STM32N657L0H3Q firmware

The first milestone blinks **D1404 (STM_LED)** on **PD6 (ball A10)**.
Sheet 14 of the rev 1.0 schematic shows +3V3 feeding the LED through
R1423 (1 kΩ), with PD6 sinking current. Low turns it on.

The firmware sets PD6 high before switching it to a low-speed push-pull
output with no internal pull. PD6 is the only GPIO this firmware configures.
It uses the existing Boot ROM CPU clock and polls SysTick with interrupts
masked. Expect roughly 200 ms per on/off phase at 400 MHz or 1.25 s at
64 MHz. The image runs from secure AXISRAM2 at 0x34180400 and is loaded
over SWD. The project has no flash programming or OTP step.

## Connect the probe

Keep the board externally powered and in development boot. J1402 pins
2–3 strap BOOT1 high on this schematic. Reset or power cycle the board
before starting the debugger so the Boot ROM can reopen SWD access.

| J1400 (TC2050) | ST-LINK signal |
| --- | --- |
| 1 | VTref / target voltage sense (+3V3 from the board) |
| 3 | GND |
| 9 | SWCLK |
| 10 | SWDIO |
| 2 | NRST (optional for this attach workflow) |

Use the pin numbers on the board connector when wiring the adapter.
VTref senses board voltage. Leave the probe's power output disconnected.

## Run the blink test

From this firmware directory in PowerShell, run .\run-blink.ps1. It builds, verifies the image in RAM, and starts the core at the reset handler over SWD. Watch D1404 after the command finishes. Rerun after a board reset.

## Interactive GDB session

From this firmware directory in PowerShell:

```powershell
.\debug.ps1
```

The script builds with the tools bundled in STM32CubeIDE 2.3.0, attaches
over SWD, loads and compares the RAM image, and pauses at `main` before
configuring PD6. When GDB reports a stop at `main`, type `continue`.
Watch D1404. Use Ctrl+C in GDB to halt and `quit` to close the debugger.
After a board reset or power cycle, rerun the script to reload the image.

For a build without a probe, run `.\build.ps1`. The ELF and
binary are in `build/`. Both scripts accept `-CubeIdeRoot` for
a different STM32CubeIDE installation.

If GDB cannot connect, check `build/gdb-server.log` and
`build/gdb-server-errors.log`. Verify the probe is visible over
USB, the board is powered, the connector pinout matches, and no other
debugger is using the probe. If GDB stops in `Fault_Handler`, inspect
`$pc` and the fault registers before changing any board configuration.

References: [ST Boot ROM manual (UM3234)](https://www.st.com/resource/en/user_manual/um3234-how-to-proceed-with-boot-rom-on-stm32n6-mcus-stmicroelectronics.pdf),
[ST STM32N657 CMSIS register definitions](https://github.com/STMicroelectronics/cmsis-device-n6/blob/main/Include/stm32n657xx.h).
