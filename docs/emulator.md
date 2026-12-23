# Emulator

It runs the complete ECU program on a PC, instruction by instruction: start-up, interrupts, timers, sensors, crank and cam signals, CAN, K-line
and EEPROM. It was written after a bad patch bricked two of these ECUs. Its first job is to find such a patch before you flash it. Its second
job is to show what the program really calculates. ROM files are only read, never changed.

- [Quick start](#quick-start)
- [How it works](#how-it-works)
- [What each part does](#what-each-part-does)
- [Commands and options](#commands-and-options)
- [Reading the result](#reading-the-result)
- [Example: the patch that bricked the ECU](#example-the-patch-that-bricked-the-ecu)
- [How verify_rom.py decides](#how-verify_rompy-decides)
- [What was checked](#what-was-checked)
- [What it does not do](#what-it-does-not-do)

## Quick start

You need Python 3 and gcc. On Windows the scripts build and start the emulator in WSL by themselves. Put your own dump at `rom/stock.bin` first.

```
python emulator/verify_rom.py modified.bin      check a ROM before flashing
python emulator/verify_rom.py --selftest        prove that the checker still finds bad ROMs
python emulator/test_stock.py                   16 signal tests on the stock ROM
python emulator/test_gateway.py gateway.bin     EEPROM over CAN, only for a ROM made by tools/eeprom_gateway.py
```

The first run builds the binary `~/.cache/legacy-emu/emu`. One second of ECU time takes about two seconds on a PC.

## How it works

```mermaid
flowchart LR
    ROM(["ROM file<br/>512 KB"]):::sensor --> CPU["CPU core<br/>m32r.c"]:::calc
    CPU <--> MEM["flash, RAM, registers"]:::table
    MEM <--> PER["peripherals<br/>board.c"]:::calc
    SIG(["your inputs<br/>rpm, ADC, CAN, K-line,<br/>port pins, EEPROM file"]):::sensor --> PER
    PER -- "interrupt request" --> CPU
    PER -- "no toggle for 200 ms" --> WD["watchdog stops the run"]:::calc
    CPU -- "undefined code,<br/>bad address" --> AN["list of anomalies"]:::calc
    WD --> OUT(["report: state, faults,<br/>frames, RAM values"]):::out
    AN --> OUT
    PER --> OUT
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

The ROM is not modified or helped along. The emulator starts at address 0 like the real CPU after power-on, and the program sets up its own
stack, RAM, timers and CAN controller. No function is replaced by a shortcut.

One pass of the main loop:

```mermaid
flowchart TD
    A["execute one instruction"]:::calc --> B{"32 instructions<br/>done?"}:::calc
    B -- "no" --> A
    B -- "yes" --> C["write the --hold values<br/>to RAM again"]:::calc
    C --> D["advance timers, crank, cams,<br/>serial ports and CAN<br/>1 µs steps"]:::calc
    D --> E{"interrupt waiting,<br/>allowed, and higher<br/>priority?"}:::calc
    E -- "yes" --> F["jump to vector 0x80"]:::calc --> G
    E -- "no" --> G{"P7.0 toggled in<br/>the last 200 ms?"}:::calc
    G -- "yes" --> A
    G -- "no" --> H(["HALTED"]):::out
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

**Time.** Every instruction counts as one cycle of a 40 MHz clock, so 40 000 instructions are 1 ms. Timers, baud rates and CAN frames are
calculated from this counter. A real CPU needs more than one cycle for some instructions, so the emulated ECU has more spare time than the
real one.

## What each part does

| File | Contents |
|---|---|
| `m32r.c`, `m32r.h` | CPU: decoder, all registers, exceptions, disassembler, memory access |
| `board.c`, `board.h` | everything around the CPU: interrupt controller, timers, ADC, serial ports, DMA, CAN, EEPROM, watchdog, engine signals |
| `emu.c` | command line, main loop, report |
| `verify_rom.py` | compares a modified ROM with the stock ROM |
| `test_stock.py`, `test_gateway.py` | tests with known answers |

### CPU core

The M32170 fetches words of 32 bits. If the top bit of the word is 1, the word is one 32-bit instruction. If it is 0, the word holds two
16-bit instructions. **A 32-bit instruction can therefore only start at an address divisible by 4.** The emulator follows this rule exactly,
and it has a table of all defined codes. A code that is not in the table raises the same exception as on the real CPU.

These events are recorded as anomalies. They do not stop the run by themselves:

| Name | Meaning |
|---|---|
| `RESERVED_INSN` | undefined instruction |
| `ADDRESS_EXC` | 16- or 32-bit access to an address that is not divisible by its size |
| `BAD_PARALLEL` | second half of a word is not allowed, almost always a misplaced 32-bit instruction |
| `UNMAPPED_READ`, `UNMAPPED_WRITE` | access outside flash, RAM and registers |
| `FLASH_WRITE` | normal store to a flash address |
| `EXEC_OUTSIDE_FLASH`, `SELF_LOOP`, `TRAP` | running from an unexpected place, a jump to itself, a software trap |

The **stock** ROM also shows `TRAP` and `FLASH_WRITE`, once and twice every 40 ms. They come from the program itself, so only a new kind of
anomaly counts as a fault.

### Memory

| Address | Contents |
|---|---|
| `0x000000–0x07FFFF` | flash, from your file, read only |
| `0x800000–0x803FFF` | peripheral registers |
| `0x804000–0x80FFFF` | RAM. The M32170 has 32 KB, up to `0x80BFFF`; the emulator allows a little more |

### Peripherals

| Part | What the emulator does |
|---|---|
| Interrupt controller | 32 vectors with their priorities and masks. Reading the vector register accepts the interrupt, as on the chip |
| Timers | TOP down counters, TMS and TML free-running counters, TOU timers, with the prescalers that the program sets |
| ADC | 2 × 16 channels, 10 bits. A conversion is ready at once. All inputs start at 512, half scale |
| Serial ports | 6 channels with real byte times. On channel 0, the K-line, the ECU hears its own bytes, as on the real one-wire bus |
| DMA | 10 channels with request, count, address steps and chaining |
| CAN | 16 message slots with ID and mask, standard IDs, 0.25 ms for a frame, no bus errors |
| Ports | outputs can be printed, inputs can be set. The ignition switch, P2 bit `0x10`, is on by default |
| EEPROM | 93C66 on P15, decoded bit by bit from chip select, clock and data. Read, write, write enable and disable. Writing takes no time |
| Watchdog | the program must toggle P7.0. The stock ROM does it about every 2 ms. After 200 ms without a toggle the run stops |

### Engine signals

```mermaid
flowchart LR
    RPM(["--engine 3000"]):::sensor --> ANG["crank angle<br/>0 to 720°"]:::calc
    ANG --> CR["crank wheel 36-2-2-2<br/>TIN6"]:::table --> INT["capture and interrupt"]:::calc
    ANG --> C1["cam 1, one pulse<br/>TIN7"]:::table --> INT
    ANG --> C2["cam 2, one pulse<br/>TIN9"]:::table --> INT
    INT --> DEC["decoder in the ROM<br/>0x19180"]:::calc --> OUT(["engine speed 80B092<br/>and cylinder"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

The wheel has 13 teeth, a gap of 2, 16 teeth, a gap of 2, 1 tooth and a gap of 2. Both edges of every tooth are sent. The ROM finds the gaps by
itself. If the wheel turns the wrong way, the ROM does not accept it. That is a good sign that the pattern is right.

There is **no engine model**. If you raise the pedal, engine speed and airflow do not follow. You set every input yourself, and the program only
sees those numbers.

## Commands and options

```
~/.cache/legacy-emu/emu run rom/stock.bin --ms 2600 --engine 3000:300:600 --adc 1.5=500 --peek 0x80B092=0:2
```

| Command | What it does |
|---|---|
| `run ROM [options]` | whole program from power-on |
| `serve ROM [options]` | keeps running in real time, for testing a logger. CAN frames come in on stdin as `7E0 0201000000000000`, all frames of the ECU go to stdout. `H ADDR=VALUE:SIZE` holds a RAM value, `P ADDR=0:SIZE` prints one |
| `cov ROM MS` | list of flash words that were executed in the first MS milliseconds |
| `dis ROM ADDRESS LENGTH` | disassembler |
| `pred ROM` | calls the 48 condition functions of the diagnosis one by one, with RAM full of zeros and full of ones |
| `cond ROM ADDRESS` | runs the condition evaluator on one condition list |

| Option for `run` | Meaning |
|---|---|
| `--ms N` | length of the run in ms of ECU time, 1000 if not given |
| `--engine RPM[:START_MS[:RAMP_MS]]` | crank and cam signals; the speed rises from 200 rpm to RPM during the ramp |
| `--cam A:B` | position of the two cam pulses in degrees after the start of the crank wheel |
| `--crank-reverse` | turns the wheel the wrong way |
| `--speed HZ` | pulses on TIN8 |
| `--adc UNIT.CHANNEL=0..1023` | analog input, see [io.csv](../definitions/io.csv) |
| `--port N=VALUE` | level on the input pins of port N; `--port 2=0` turns the ignition off |
| `--can MS:ID:HEX` | one CAN frame to the ECU at the given time. Also prints all frames that the ECU sends |
| `--can-every PERIOD:ID:HEX[:BYTE]` | repeated frame; the byte with this number counts up |
| `--send CHANNEL@MS:HEX` | bytes to a serial port, channel 0 = K-line |
| `--eeprom FILE`, `--eeprom-out FILE` | contents of the EEPROM at the start and at the end, 512 bytes. Without it the EEPROM does not answer |
| `--poke ADDR=VALUE[:SIZE]` | writes a RAM value once, before the start |
| `--hold ADDR=VALUE[:SIZE]` | writes it again every 32 instructions, so the program cannot change it for long |
| `--peek ADDR=0:SIZE` | prints a RAM value at the end; SIZE is 1, 2 or 4 bytes |
| `--ram-out FILE` | saves the whole RAM. Two runs with one changed input show what depends on it |
| `--watch ADDR` | when a function was reached for the first time and how often |
| `--prof`, `--cov-out FILE`, `--tail N` | busiest instructions, map of executed code, last N instructions |
| `--ports`, `--sio` | prints every change of an output pin, every serial byte |
| `--wdt MS`, `--anomalies N` | watchdog time (0 = off), how many anomalies are printed |

## Reading the result

The command above ends like this:

```
RESULT RUNNING t=2600.00ms insns=104000000
  main_loop_reached=1.091ms main_loop_count=95356 soft_restarts=0
  watchdog toggles=1299 max_gap=3.054ms
  irqs: [AC]=2598 [B0]=1 [B4]=6059 [BC]=248 [C0]=2599 [10C]=832
  can: tx=832 rx=0
  stored_dtc: P0851(#43) P0852(#47) P1518(#62) P0512(#63) P0137(#176) P0138(#182) P0600(#360) P0607(#368)
  anomalies: FLASH_WRITE=130 TRAP=65
  peek 80B092 = 12000
```

- `RUNNING` means that the program was still alive at the end. `HALTED` comes with a reason.
- `max_gap` is the longest time without a watchdog toggle. The limit of the real watchdog chip is not known, 200 ms is only the limit of the emulator.
- `irqs` counts the interrupts by vector address: `[AC]` and `[C0]` come once per ms, `[10C]` is CAN,
  `[B4]` follows the crank and cam edges, and `[BC]` appears only when the engine turns.
- `stored_dtc` lists fault codes with their number in the ROM. Some are always there, because half scale is not a plausible value for every sensor
  and no other ECU answers on the CAN bus. Compare with a stock run instead of expecting an empty list.
- `80B092` is engine speed × 4, so 12000 means 3000 rpm.

The exit code of `emu run` is 2 when there is any anomaly, also for the stock ROM. For a verdict use `verify_rom.py`.

## Example: the patch that bricked the ECU

The patch replaced code at `0x312C4`. It put a 32-bit call at `0x312C6`, which is not divisible by 4. Its checksums were correct, and
flashing tools accepted it.

```
[!] BAD_PARALLEL       pc=312C6 ... second half-word FE01 has MSB=1 and is not NOP (32-bit insn on a misaligned address?)
[!] RESERVED_INSN      pc=312C8 ... undefined encoding 2DF5
RESULT HALTED t=208.16ms
  why: external watchdog: P70 was not toggled in time
    0410C  RTE
    312C8  .half 2DF5  <<UNDEFINED>>
    00020  BRA.L 04004
    04004  BRA.L 0410C
    0410C  RTE
```

```mermaid
flowchart LR
    A["0x312C8<br/>undefined instruction"]:::calc --> B["exception vector<br/>0x20"]:::calc --> C["handler 0x410C<br/>only RTE: return"]:::calc
    C --> A
    C -. "P7.0 stands still" .-> D["watchdog resets the CPU"]:::calc --> E["start-up, about 9 ms"]:::calc --> A
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
```

The program hangs about 9 ms after power-on. The real ECU repeats this forever and never answers a request on CAN or K-line. The way back is
[JTAG](recovery.md).

## How verify_rom.py decides

```mermaid
flowchart TD
    N(["modified ROM"]):::sensor --> S["static checks<br/>size, ECU ID, 55AACC33,<br/>both checksums, word 0x8100"]:::calc
    N --> P["48 condition functions<br/>called one by one"]:::calc
    N --> B1["3 s with ignition on<br/>and 0.6 s with ignition off"]:::calc
    O(["stock ROM"]):::sensor --> B2["the same two runs"]:::calc
    B1 --> Q["identification request<br/>over K-line and CAN"]:::calc
    B1 --> C{"compare"}:::calc
    B2 --> C
    S --> V{"any problem?"}:::calc
    P --> V
    Q --> V
    C -- "stops, new anomaly,<br/>new P06xx code" --> V
    C -- "other new fault code" --> W(["WARN"]):::out
    V -- "yes" --> X(["DO NOT FLASH<br/>exit code 2"]):::out
    V -- "no" --> Y(["no blocking problem found<br/>exit code 0"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

- The run lasts 3 s because the ROM needs about 2.5 s to check its own checksum. A wrong checksum then stores P0605.
- It also counts how many changed words the stock ROM executes during start-up. A change in code that never runs in the test is **not** proven to be good.
- The self-test gives it three files: the stock ROM, a ROM with an instruction at a wrong address and a ROM with a stale checksum. It must accept
  the first and refuse the other two.

"No blocking problem found" means that the ECU should start and stay reachable. It does **not** mean that fuel and ignition values are safe for the
engine.

## What was checked

| Test | Result |
|---|---|
| Crank and cam decoder at 800, 3000 and 6000 rpm | speed within 0.3 %, no sync errors |
| Wheel turned the wrong way | not accepted by the ROM |
| Vehicle speed from CAN frame 512, two values | within 1 km/h |
| 9 analog inputs: battery, airflow, pedal, throttle, temperatures, heater current | the right RAM variable follows |
| CAN identification and the period of the sent frames | ECU ID and CALID are right, 410 to 412 every 10 ms, 600 every 50 ms |
| EEPROM read over CAN with the gateway ROM | all 256 words are right, one block of 64 words written |
| Table lookups | 115 tables give the value that the definition predicts |
| Two bricked ECUs | the program read from them hangs in the emulator as well |
| Real ECU, pins recorded over JTAG | P7.0, P7.1 and P21.2 toggle at the same moments |

The first five lines are the 16 tests of `test_stock.py`.

## What it does not do

- No combustion, knock, exhaust gas or oil pressure. It cannot tell you if a map is safe or gives more power.
- No other ECUs on the CAN bus and no immobiliser. Send the frames you need with `--can-every`.
- It does not emulate erasing or programming flash, so it cannot test a flashing tool.
- Timing is approximate, see above. A patch that makes the program too slow for the real CPU can pass here.
- P13.7, P10.1, P15.5 and P14.2/3 move in the emulator but did not on the bench, where no sensors were connected. The reason is not known.
- `emu.c` and `verify_rom.py` contain addresses of the program 4B44307106. For another ROM they must be changed. The CPU core and most of the
  peripherals should work for other M32R ECUs, which was not tested.
