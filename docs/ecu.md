# The ECU

Each fact says where it comes from: **hardware** (seen on a real ECU), **emulator** (the original program reacted to a given signal)
or **code** (read from the disassembly only).

```mermaid
flowchart LR
    S1(["crank and cam sensors"]):::sensor --> CPU
    S2(["16 analog inputs<br/>airflow, pressure, pedal,<br/>temperatures, knock"]):::sensor --> CPU
    S3(["switches"]):::sensor --> CPU
    CPU["CPU M32170F4<br/>512 KB flash, 32 KB RAM"]:::calc
    EE["EEPROM I201<br/>93C66, 512 bytes"]:::table <--> CPU
    WD["watchdog<br/>on P7.0"]:::calc -- "reset" --> CPU
    JT(["JTAG pads N002"]):::sensor <--> CPU
    CPU --> O1(["injectors, coils"]):::out
    CPU --> O2(["throttle motor,<br/>cam and EGR valves"]):::out
    CPU <--> CAN(["CAN 500 kbit/s"]):::out
    CPU <--> KL(["K-line"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

What the program does with these signals: [software.md](software.md).

## Parts

- CPU M32170F4, 240 pins, big endian, 512 KB flash, 32 KB RAM at 0x804000-0x80BFFF, registers at 0x800000 (hardware)
- Serial EEPROM I201, 93C66, 256 words of 16 bits (hardware)
- External watchdog on P7.0. The program toggles it every 2 ms (hardware). If the program hangs, the watchdog resets the CPU forever.

## Flash

| Addresses | Contents |
|---|---|
| 0x00000-0x03FFF | block 0: reset code, factory CAN loader |
| 0x04000-0x07FFF | blocks 1 and 2: start code, checksum test |
| 0x08000-0x11FFF | calibration |
| 0x12000-0x7FFFF | program and tables |
| 0x7FFE8, 0x7FFEC | sum and XOR of 0x6000-0x7FFF |
| 0x7FFF0, 0x7FFF4 | sum and XOR of 0x0-0x7FFEF without the word at 0x10000 |
| 0x7FFFC | `55AACC33`, needed to start the application |

Blocks: 0 = 16 KB, 1 and 2 = 8 KB, 3 = 32 KB, 4 to 10 = 64 KB. No block is locked (hardware).

The number at 0x8100 is a calibration constant, not a checksum. Tools that "correct" it change the calibration. A wrong checksum stores P0605.

## Why a patch can brick it

The CPU fetches 32-bit words. A 32-bit instruction can only start at an address divisible by 4. A patch that puts a `BL` on an odd
halfword gives an undefined instruction. The handler for that is a bare `RTE`, which returns to the same instruction, so the CPU
hangs, the watchdog resets it and everything starts again.

```mermaid
flowchart TD
    A(["patch puts a 32 bit instruction<br/>on an odd halfword"]):::sensor --> B["CPU: undefined instruction"]:::calc
    B --> C["handler is a bare RTE"]:::calc --> B
    C --> D["P7.0 stops toggling"]:::calc --> E["watchdog resets the CPU"]:::calc
    E --> F["the program starts again<br/>and hangs again"]:::calc --> B
    F --> G(["dead on CAN and K-line,<br/>only JTAG is left"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

## Factory CAN loader

Services 31, 34, 35, B6, B7, 37 in block 0: erase blocks 1-10, write and read flash (code). The **running application** copies the
loader to RAM at 0x806000 and jumps there. After a reset with no valid `55AACC33` the ECU jumps to the same address without copying.
So there is no recovery mode: once the application hangs, CAN flashing is gone and JTAG is the way back.

Service 34 only accepts addresses below 0x80000. The loader cannot take a program into RAM.

## CAN

500 kbit/s, sample point 75 %. Diagnostics: request 7E0, answer 7E8, both SSM (`A8`, `AA`, `B8`) and OBD services (hardware and emulator).
The ECU sends 410, 411, 412 every 10 ms and 600 every 50 ms (emulator). Vehicle speed comes from frame 512 (emulator).
Full list: [definitions/can.csv](../definitions/can.csv).

`A8` does not read free addresses. The number is an index into the pointer table at 0x7C434 with 0x350 entries. Over CAN several values in one request work only if the first one is 0, see [logger.md](logger.md). `B8` writes only number 0x60 (code).

## Crank and cams

Crank wheel 36-2-2-2 on TIN6: 13 teeth, gap, 16 teeth, gap, 1 tooth, gap. Cams on TIN7 and TIN9, one pulse each in two turns.
With these signals the program shows the right speed from 700 to 6500 rpm. It rejects the wheel turned the wrong way (emulator).

## Analog inputs

See [definitions/io.csv](../definitions/io.csv). 16 channels are identified, 6 more react but their sensor is not known.

## EEPROM

Microwire on P15: CS P15.4, CLK P15.3, DI P15.2, DO P15.1 (hardware). ROM functions: 0x2E78C read word, 0x2E7C0 write word,
0x2E800 write enable, 0x2E81C write disable. Layout: [definitions/eeprom.csv](../definitions/eeprom.csv).

The program holds a service function for the EEPROM (0x2FAF0) that is turned off and not connected to anything.
`tools/eeprom_gateway.py` turns it on and connects it to SSM. No map changes. **Tested in the emulator only.**
