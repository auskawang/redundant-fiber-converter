# First fully working RAVEN firmware

Bench acceptance reported by the operator on 2026-11-28. Both boards booted from external NOR and the complete setup worked after flashing. This demo baseline includes protected laptop-to-laptop data, warning-triggered FRER, cross-board STM32 ping, and local and peer Ethernet telemetry without an ST-LINK attached. The scripted fault injection build is separate.

| File | Board | NOR offset |
| --- | --- | --- |
| raven1-demo-nor.bin | RAVEN1 | 0xA0000 |
| raven2-demo-nor.bin | RAVEN2 | 0xA0000 |
| raven-demo-primary-sector.bin | Both | 0x0 |

The archived raven-telemetry.py is the matching laptop viewer. SHA256SUMS.txt records the hashes of the archived files. The application slot files were copied from the packages used for programming. No new hardware readback was performed while creating this archive.

## Restoring the baseline

Check the archive hashes, then stage copies of the exact archived slot images under the original names in the firmware build directory. Preserve any newer build artifacts separately before replacing them. Do not rebuild the demo if restoring these exact binaries.

With the matching board in development mode, use program-nor.ps1 -RavenBridge 1 or 2, -RavenDemo and -ReadDemo to back up the currently installed slot. Then use -Program -ExpectedDemo with the full path from that same board's backup. Verify programming at 0xA0000. If the demo loader already verifies at 0x0, leave it in place. If it differs, use the existing primary-sector backup and guarded -ExpectedPrimary workflow with the archived loader staged in build.

Boot both boards from external flash, disconnect ST-LINK, and verify laptop-to-laptop traffic and local and cross-board ping while Ethernet telemetry is updating.
