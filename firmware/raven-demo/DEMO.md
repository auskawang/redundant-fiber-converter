# RAVEN demo firmware archive

This is the standalone STM32N6 bench firmware used to run the hardware demo and characterize FRER. Use this directory as the PowerShell working directory for the commands below.

| Path | Contents |
| --- | --- |
| Root | Firmware source, linker and startup files, build and NOR programming scripts, and laptop telemetry viewer |
| bench/ | ADC, INA, SFP and link diagnostics, failover characterization, and traffic test tools |
| plots/ | Latest slide figures and plotting tools |
| plots/history/ | Earlier plots and slide revisions |
| results/ | Timing and event logs for the 60-trial failover run |
| bootloader-images/ | Legacy bootloader and primary-sector images retained for recovery and older tooling |
| releases/2026-11-28-first-full-working/ | Verified demo baseline with each board's NOR application, common bootloader, matching viewer, checksums and restore notes |
| build/ | Local build and staging directory created by the scripts |

## Build and bench

From PowerShell in this directory, build the demo packages with:

```powershell
.\build-raven-bridge.ps1 -Board 1 -Demo
.\build-raven-bridge.ps1 -Board 2 -Demo
```

For an exact rollback, follow the [release notes](releases/2026-11-28-first-full-working/README.md). In particular, copy the archived binaries into the local build directory before programming them. Use the existing per-board NOR backup and verification workflow.

Run bench tools by adding the bench prefix to the command. For example:

```powershell
python .\bench\characterize-raven-frer.py --help
```

The one-board telemetry viewer remains at the root. Run it with the appropriate board number:

```powershell
python .\raven-telemetry.py --board 1 --once
```

## Measurement archive

The 60-trial data contains 30 gradual FRER trials and 30 abrupt LOS trials. The latest gradual throughput overlay excludes three visually identified runs. The heatmap and timing statistics use all 30 gradual trials. The left throughput panel shows the measured abrupt trials. Raw capture files remain in the original bench workspace and are needed to regenerate throughput charts. The [bench README](README.md) documents the initial blink milestone.

