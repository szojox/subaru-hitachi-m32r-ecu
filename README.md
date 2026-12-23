# Subaru Hitachi M32R ECU: JTAG recovery, emulator and definitions

Free tools and notes for the engine ECU **WA12212970WWW / 22611-AM130** (program 4B44307106, CALID D1624EC3T), used in the
2007 JDM Legacy BP5 with the EJ204. The CPU is a Renesas/Mitsubishi **M32170F4** with 512 KB of flash.

Bad flashes left two of these ECUs in an endless reset loop, dead on CAN and K-line. The stock program was written back through
the JTAG pads on the board with a cheap USB adapter. Paid scripts exist for this job. This one is free.

![Board overview](images/01_board_overview.jpg)

## What works

| | State |
|---|---|
| Read the 512 KB flash over JTAG | works on a real ECU |
| Erase, write and verify the flash over JTAG | works on two real ECUs: three blocks written, whole flash compared. Both boot and answer on CAN |
| Read the serial EEPROM over JTAG | works on a real ECU |
| Emulator of the ECU with crank, cams, analog inputs, CAN, K-line and EEPROM | runs the stock program, 16 of 16 signal tests pass |
| Check of a modified ROM before flashing | catches the kind of patch that bricked this ECU |
| Definitions: 741 tables, SSM parameters, fault codes, RAM, functions | see [docs/definitions.md](docs/definitions.md) for how sure each one is |
| CAN logger: 27 values to a CSV file, any J2534 interface | every column checked against the emulated ECU. Not used with a real ECU yet |
| Read and write the EEPROM over CAN | emulator only, needs a patched program |

Both recovered ECUs were tested on the bench: identification, reading and clearing fault codes over CAN. They have not been in a car yet.

## Start here

1. [docs/hardware.md](docs/hardware.md): where to solder, bridges, wires, 12 V supply, adapter settings.
2. [docs/recovery.md](docs/recovery.md): read, write and verify, step by step.
3. [docs/m32170-debug.md](docs/m32170-debug.md): how the undocumented M32170 debug port works.
4. [docs/ecu.md](docs/ecu.md): memory map, factory CAN loader, CAN frames, inputs, EEPROM.
5. [docs/software.md](docs/software.md): **how the engine program works**, with diagrams: airflow, fuel, ignition, knock, cams, throttle, idle, limiters, diagnostics.
6. [docs/emulator.md](docs/emulator.md): how the emulator works and how to check a ROM before you flash it.
7. [docs/software-checks.md](docs/software-checks.md): the emulator runs behind the software description.
8. [docs/logger.md](docs/logger.md): record a drive to a CSV file.

The same kind of description for a six-cylinder ECU: [subaru-outback-3.0r-d2uh003r](https://github.com/szojox/subaru-outback-3.0r-d2uh003r).

## Folders

- `tools/` JTAG read, write and EEPROM tools (Windows, CH347 adapter), checksum fix, EEPROM gateway patch
- `emulator/` the emulator in C and the tests in Python (Linux, or Windows with WSL)
- `logger/` CAN logger for Windows, one C# file, with tests that need no car
- `definitions/` CSV files and a TunerPro XDF
- `images/` marked board photos
- `rom/` empty; put your own dump there

## Before you start

- **No ROM files here**, and please do not ask for them. Read your own ECU first and keep that file.
- You can destroy the ECU, or an engine with a bad map. Everything here comes without warranty.
- An EEPROM dump holds the VIN and the immobiliser data of the car. Do not post it.

## Credits and licence

GPL-3.0, see [LICENSE](LICENSE).

- Debug register numbers: [FastECU](https://github.com/miikasyvanen/FastECU) by Miika Syvänen.
- Names of SSM parameters and fault codes: [FreeSSM](https://github.com/Comer352L/FreeSSM).
- CPU registers and flash commands: Renesas 32170/32174 Group User's Manual.
- Reverse engineering, soldering and hardware tests: [szojox](https://github.com/szojox).
