# RAVEN firmware bring-up

## 1. Prove power-on boot with PD6

On a power cycle in flash boot mode, the STM32N657 Boot ROM looks for a first-stage bootloader (FSBL) on the NOR, copies it to internal SRAM, and transfers control. The first FSBL blinks D1404 so the result is visible without a probe. It uses the same PD6-only payload as the tested RAM blink. The project keeps the ROM clock configuration for this milestone.

Run `.\build-fsbl.ps1` from this directory to build `build\blink-fsbl.bin`. STM32 SigningTool adds an unsigned development header (v2.3). The ROM image starts at SRAM `0x34180000`, vectors at `0x34180400`, and the reset entry comes from the payload's Thumb vector. This command works offline.

### Flash wiring and bench gates

The project CPL lists U1600 as W25Q16JVUXIQ TR, a 3.3 V, 2 MiB serial NOR. Confirm the populated part. Sheet 14 routes PN1 = CS#, PN2 = IO0, PN3 = IO1, PN4 = IO2, PN5 = IO3, PN6 = CLK. The STM32 Boot ROM uses XSPI1 on XSPIM port 2 with single-line `0x0B` Fast Read, 24-bit addresses and eight dummy clocks. This matches the Winbond command format. Verify U1600 supply and VDDIO3, and check CS#/WP#/HOLD# idle levels on the assembled board.

1. With BOOT1 high and ST-LINK connected, reset the board. Run `.\program-nor.ps1` for a read-only JEDEC ID and Fast Read check. The -IQ part is expected to return EF 40 15. Image check 1 means the image region is blank.
2. Run `.\program-nor.ps1 -Program` to write the FSBL and verify every byte using the ROM's Fast Read command. The RAM helper drives only PN1–PN6. It programs a blank image region or accepts an exact match. It stops on unexpected data and issues no erase command. Keep the packaged image for retries. The ROM's secondary slot at offset 0x40000 is reserved.
3. After verified readback, select flash boot with BOOT0=0 and BOOT1=0, disconnect the probe and power-cycle. Look for D1404. For SWD recovery, restore development boot and reset. No OTP or lifecycle changes are part of this milestone.

## 2. Application handoff verified

The board cold-boots to the double-blink application with ST-LINK disconnected. NOR offset 0 contains the verified primary loader, offset 0x40000 holds the original blink image as ROM fallback, and offset 0x80000 holds the application. The primary loader checks the application header, bounds and CRC before handing off at SRAM 0x34184000.


## 3. Enable board interfaces in measured steps

| Stage | First bench pass |
| --- | --- |
| ADC and board telemetry | Verify VREF+ source and analog rail, map divider ratios and source impedance, then sample one known rail and compare with a DMM before adding channels. |
| Power control and switch management | Verify reset states and pulls for load enables. Bring up rails in the schematic's required order, check power-good, then release the switch reset. Read the switch identity over its confirmed management interface. |
| RGMII | Confirm MAC-to-MAC port mode, I/O voltages, clock directions and delay ownership at both ends. Inspect clocks and test frames and error counters before adding VLAN/failover logic. |
| Remaining I/O | Add I2C, SFP control and USB in separate bring-up steps with one observable pass condition each. |

Treat the existing CubeMX IOC as a pin-assignment reference. Bring the generated register and pin setup into the firmware per stage, with explicit ownership of each load-enable and reset signal.

### First ADC bench check: +3V3 on PA1

Schematic Rev 1.0 sheets 9 and 14 route +3V3 through R908 (18 kΩ top) and R915 (10 kΩ bottom) to VSNS_3V3, then to PA1 / ADC1_INP1 (ball W12). PA0 / ADC1_INP0 measures VSNS_1V8. The current CubeMX IOC selects ADC1 channel 0, so the +3V3 test needs channel 1.

Measure TP900 to board GND for the rail, the R908/R915 junction for the ADC input if accessible, TP1502 for +1V8_STM, and the VREF+ side of R1513 if accessible (sheet 15). At nominal 3.30 V, the divider gives 1.179 V and has 6.43 kΩ Thévenin resistance. VREF+ and VDDA18ADC are fed from +1V8_STM with R1513 fitted. Use the measured VREF+ when converting codes. RM0486 Rev 4 §34, Table 272 specifies VREFBUF external-reference mode (ENVR=0, HIZ=1).

Use a RAM-only test application during development boot. Keep the PD6 heartbeat, configure PA1 as analog and sample only ADC1 channel 1. Use one software-triggered single-ended channel with calibration and a long acquisition time for the first DMM comparison. Read raw codes over SWD and compare the inferred input and rail voltages with the same powered board. With 1.800 V reference and 12-bit resolution, nominal raw code is about 2681. Bench baseline reported by the user: TP900 3.284 V, TP1502 1.797 V, R908 sense node 1.173 V, and R1513 VREF+ 1.796 V. The expected 12-bit code is approximately 2675.

In development boot, run .\run-handoff.ps1 -Adc. Read four words at 0x34187000 over SWD for status, PA1 raw average, sample count, and VREFINT average. The current diagnostic uses 8-bit conversion, so multiply the raw code by measured VREF+ / 255. Status 1 means ready. Status E001 through E006 identify supply, ADC startup, calibration, external conversion, internal conversion, and resolution switch problems respectively.

2026-11-24 bench results: 12-bit PA1 at 1499.5 cycles was 1144 counts and at 46.5 cycles was 1305 counts. VREFINT was 1817 counts (0.797 V with measured VREF+). The 6.43 kΩ divider exceeds the DS14791 Rev 11 Table 100 12-bit maximum of 1 kΩ, but is inside the 8-bit limit of 22 kΩ. In 8-bit mode PA1 was 71 counts (about 0.50 V) and VREFINT was 114 counts (about 0.80 V). The user confirmed the sense node was about 1.17 V and connected to PA1. The PA1 discrepancy remains unresolved.

Sources: [ST UM3234 Rev 5, sections 3.4.5 and 3.5.3](https://www.st.com/resource/en/user_manual/um3234-how-to-proceed-with-boot-rom-on-stm32n6-mcus-stmicroelectronics.pdf), [ST application note, STM32N6 in CubeIDE](https://www.st.com/resource/en/application_note/dm01157905.pdf), Winbond W25Q16JV Rev I section 8.2.13 and Figure 16, schematic Rev 1.0 sheets 14–16, ECE4723 project CPL.

### Live voltage-sense scan

In development boot, connect ST-LINK and reset. Run .\run-handoff.ps1 -AdcScan, then .\monitor-adc.ps1. Use -Once for a snapshot and Ctrl+C to stop displaying updates. The monitor shows each external voltage sense channel's raw 8-bit count and ADC pin voltage, plus VREFINT. Pass -ReferenceV to use a different measured reference. The ADC pin voltage column is the divided signal. Estimated rail voltage multiplies it by (Rtop + Rbottom) / Rbottom using nominal schematic values. A full-scale code is flagged as a lower bound. The diagnostic leaves rail-enable pins alone and runs from SRAM.

### ADC external input switch security

2026-11-24, RAVEN board, STM32N657 Rev B, STLINK-V3SET over SWD. RM0486 Rev 4 pp. 192 and 792 state that the ADC12 analog switch remains open for a secure GPIO when ADC12 is nonsecure. Live readback showed GPIOB_SECCFGR = 0xFFFF and RIFSC_RISC_SECCFGR2.SEC64 = 0. The RAM firmware now sets and verifies only SEC64 (ADC12) before initializing the converters. A near-zero PB10 read 61 counts with PCSEL either set or cleared before the fix. After the change, all eight individual readings were 0. The full scan measured PA0 at 0.902 V, PA1 at 1.176 V, PB10 at 0.000 V and VREFINT at 0.803 V using the measured 1.796 V external reference. The reference DMM readings were 0.892 V, about 1.17 V and near 0 V respectively. Other channels require their own DMM comparison. The fix was verified in SRAM.


### Combined board dashboard and log-only INA alert

In development boot, run .\run-handoff.ps1 -BoardDiag, then python .\board-dashboard.py. Use Python with Tkinter and close any other ST-LINK monitors while the dashboard is polling. Add --once to print a single snapshot. The dashboard reads SRAM and core status over SWD. It shows the active RAM application, fault registers, 12 voltage sense channels, three INA bus/shunt/current/power channels, and a selectable trend with editable low/high display limits. The limits apply to the selected plot metric in the desktop app.

The BoardDiag image runs a one-shot log-only self-test if the 1.15 V rail reads below 0.4 V. It arms an INA bus-undervoltage alert for channel 3, polls PP10, reads FLAGS, and disarms the slot. The test does not drive reset or any rail enable. Verified on 2026-11-24: PP10 asserted and released, FLAGS 0x1080 (slot 1 + conversion ready). The dashboard trends are sampled SWD telemetry. Use the scope for rail ramps, ripple and short transients.


### Browser dashboard

With BoardDiag running, run python .\serve-dashboard.py and open http://127.0.0.1:8765/ on the same PC. The dashboard reads live telemetry over ST-LINK. Close any other monitor that is using the probe. The SVG defaults to an automatically scaled Y-axis based on visible samples. Pick a time window, pause the trace, or switch to Include zero. Display limits do not affect the automatic axis and never write to the board.

## Ethernet switch power sequence (RAM diagnostic)

Build offline with `.\run-handoff.ps1 -EthPower -BuildOnly`. This builds `build/eth-power.bin` and stops before any programmer command. The first bench image intentionally holds the switch in reset. With the SFP cages empty, capture switched 3.3 V, switch-side 1.15 V, BUCK_1V15_PG, and the switch nRESET. TP2005 is the supervisor nMR node. Use the LAN nRESET net on the switch side of R2031 for the actual reset output.

PD11 and PB6 control the load switch and buck. PE8 drives supervisor nMR open-drain through the fitted R2063. PD5 reads active-low load fault and PB13 reads active-high buck PGOOD. This mapping comes from the November 5 schematic, sheet 14. The ADC reads PA1, PF3 and PA11 with the measured 1.796 V external reference and nominal divider resistances. Bench qualification windows are 3.135-3.465 V and 1.100-1.200 V. These are provisional ADC gates. Scope the actual pin-supply ramps and downstream branches against DS00006065D section 5.3.

Both switch rails must read below 200 mV for at least 160 ms while main 3.3 V is in range. After the 3.3 V enable, the image allows up to 20 ms for switched 3.3 V to qualify and 85 ms total for both rails to qualify. Each enabled rail qualifies after three successive samples. The image continuously monitors both rails, main 3.3 V, fault and PGOOD after qualification. A failure holds reset, disables core then switched 3.3 V, and latches the first fault until restart.

The later reset-release variant takes `-EthClockSettleMs` with a measured conservative clock startup bound. It waits that bound plus 3 ms after core qualification, releases nMR, and monitors for 285 ms through the supervisor timeout. The resulting phase records a commanded release. Verify actual nRESET and switch readiness separately before enabling management or RGMII traffic.

SWD diagnostic record at `0x34187100` (44-byte header, 32-bit words, followed by the stage log): magic `0x45544850`, phase, fault, phase at fault, main/switched/core mV, PD5 fault and PB13 PGOOD input bits, switched/core qualification times in ms since the 3.3 V enable, ADC init status. See `eth-power.c` enums for phase and fault codes. Phase 4 means rails qualified and reset held.

For the first bench run, use `.\run-eth-power.ps1` in development boot with ST-LINK connected. It launches the reset-held SRAM diagnostic and prints the committed stage snapshots with STM32 timestamps. It returns after startup qualification or throws on a latched fault. The firmware keeps monitoring the rails after the runner exits.

Any sampled switch-side 1.15 V estimate at or above 1300 mV trips CORE_OVERVOLTAGE (fault 10) during startup or steady state. Firmware asserts reset, drops the buck enable, then drops switched 3.3 V. The existing tighter qualification window still applies. This is a sampled ADC trip and its threshold depends on VREF+ and divider accuracy.

Use .\run-eth-power.ps1 -Preflight to isolate GPIO and ADC setup. Both enables stay low and manual reset remains asserted. Compare FLT_N at each checkpoint and during the 160 ms ADC observation. The first GPIO checkpoint occurs after STM32 reset/handoff and input-mode configuration.

The isolated Ethernet load-switch bench pulse uses .\run-handoff.ps1 -EthPower -EthLoadPulse. It configures PB6 and PD11 low, waits 160 ms, pulses PD11 once for 20 ms and drops PD11 low again. It requires the HSI CPU clock and leaves the ADC, FLT input, manual reset and Ethernet interfaces alone. Capture TP910, switched output and FLT on the scope. PB6 stays driven low throughout the pulse.

Use .\run-eth-power.ps1 -LiveIna for the reset-held sequence followed by live 1.15 V INA current, bus voltage, and power. Only launch this to start a fresh run. Stop the terminal display with Ctrl+C. Resume it with -MonitorOnly -LiveIna to preserve the running image. INA errors are reported separately from rail trips.

The -LiveIna terminal view also shows all 12 schematic voltage-sense ADC inputs. It scans one diagnostic input per protection loop and publishes complete sweeps. PA11 remains the dedicated 1.30 V core trip input. The ADC table shows counts, divided pin voltages and divider-corrected estimates.

To add reset release to the live view, run .\run-eth-power.ps1 -LiveIna -EthClockSettleMs <bound-ms>. Substitute a conservative whole-millisecond bound measured from core rail qualification to stable 25 MHz. The firmware holds PE8 low through that bound plus 3 ms, releases PE8 open-drain, and checks the rails for another 285 ms before entering live monitoring. Capture supervisor nMR and the LAN nRESET side of R2031 to verify the actual release. Firmware does not infer LAN readiness from the timeout.

With the confirmed GPIO4-7 route and management straps, use .\run-eth-power.ps1 -SpiProbe -EthClockSettleMs <bound-ms> for the SPI4 transport milestone. Optionally add -LiveIna. PB0 is GPIO chip select, PB7 MOSI, PE13 MISO, and PE2 SCK. The diagnostic writes IF_CTRL 0x401C once and reads IF_CFGSTAT 0x4020 twice, with 15 padding bytes per read. Expect 0x0000000F twice. Probe TP2001 through TP2004 on the switch side. This pass validates the transport, not the device ID. Chip-ID register location and mask still require the exact LAN96455F definitions.

Use .\run-eth-power.ps1 -SpiReadOnly -EthClockSettleMs <bound-ms> for a fresh power/reset sequence and a single IF_CFGSTAT read before any LAN register writes. The terminal prints the full 22-byte MISO frame and the word at the reset-default payload offset.

SPI baseline: the user measured two stable rails, clock and reset release, and the read-only IF_CFGSTAT returned 0x0000000F after moving the zero-ohm links from GPIO4-7 to GPIO0-3 under BOOT_MODE=011 and MGMT_MODE=11. Reuse .\run-eth-power.ps1 -SpiProof -EthClockSettleMs <bound-ms> for an identical before/after comparison with BOOT_MODE=000. The baseline requires two status reads of 0xF and two matching CHIP_ID reads with PARTID=0x6455 and ONE=1. The BUILDID candidate is informational. No switch registers are written.

SPI read proof passed on the bench in both BOOT_MODE=011 and BOOT_MODE=000 with the GPIO0-3 links and MGMT_MODE=11. Both modes returned IF_CFGSTAT=0x0000000F and CHIP_ID=0x06455445 twice. For reversible write proof, use .\run-eth-power.ps1 -SpiWriteProof -EthClockSettleMs <bound-ms>. It checks identity, writes IF_CFGSTAT padding 15 to 2, reads with two padding bytes, restores 15, and verifies the restored setting. The rail checks remain active. Bench PASS in BOOT_MODE=000, MGMT_MODE=11, GPIO0-3. CHIP_ID was 0x06455445 twice, and IF_CFGSTAT read back 0x00000002 after the change and 0x0000000F after restoration. Rail checks passed.

Next bench step: .\run-eth-power.ps1 -SpiCoreInit -EthClockSettleMs <bound-ms>, with BOOT_MODE=000, MGMT_MODE=11, and GPIO0-3 routing. Confirm identity, check CORE_ENA is clear, request RAM initialization, poll until idle, then set and verify CORE_ENA. Keep external ports disconnected for this core-only test. Hardware verification is pending.

Switch-core bench PASS: RESET_CFG changed from 0x00000000 to 0x00000001 and RAM_INIT was clear on the first poll. Port 0 diagnostic: .\run-eth-power.ps1 -SpiPort0 -EthClockSettleMs <bound-ms>. Port 0 maps to Clause 22 PHY address 1 on internal MIIM1 at 0x40BC. Match the Linux MFD/MIIM setup by pulsing the common CuPHY reset bit at 0x10048 and wait at least 500 ms before polling. This reset is shared by the integrated copper PHYs. The initial read-only test saw MIIM_DATA=0x0003FFFF before the shared reset step was added. Each sweep reads PHY ID registers 2 and 3 and reads BMSR twice. It changes no PHY registers and configures no forwarding. Use -MonitorOnly -SpiPort0 to resume. Port 0 bench PASS: CUPHY_COMMON_CFG changed from 0x00000006 to 0x00000007; PHY_ID=0x002216D0, BMSR=0x796D twice, link up and auto-negotiation complete.

SPI launch modes now default to a 10 ms clock-settle bound. Override with -EthClockSettleMs when needed. Running .\run-eth-power.ps1 with no options now launches the port 0 diagnostic over the GPIO0-3 SPI route. Use -PowerOnly for the original sequence with reset held. Explicit SPI diagnostic and monitor modes remain available.

Port 1 uses the debug RJ45 and internal MIIM1 Clause 22 PHY address 2. Run .\run-eth-power.ps1 -SpiPort1 and watch link transition from DOWN to UP when connecting a powered peer. Use -MonitorOnly -SpiPort1 to resume the display. Port 1 bench verification pending.

Managed two-port bench forwarding: with BOOT_MODE=000 and only the two RJ45 peers attached, run .\run-eth-power.ps1 -SpiForward. The test waits for both links and 1000BASE-T full-duplex common advertisement, then programs the two copper MACs and restricts source forwarding to port 0 <-> port 1. This is a one-time bench configuration. Use IP 192.168.50.10/24 and .11/24 and ping in both directions once the terminal reports Forwarding READY. Hardware and counter verification pending.
