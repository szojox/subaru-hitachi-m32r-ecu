# How the engine software works

This page describes what the program of the ECU (4B44307106, CALID D1624EC3T, 2007 Legacy BP5 with the EJ204) does: which sensor goes into which table, how the results are combined and what comes out. It was written from the machine code of the stock ROM. Many of the numbers were checked by running that code in the [emulator](emulator.md); the runs are listed in [software-checks.md](software-checks.md).

- [Reading this page](#reading-this-page)
- [1. Overview](#1-overview)
- [2. Start-up, tasks and checksums](#2-start-up-tasks-and-checksums)
- [3. Airflow and engine load](#3-airflow-and-engine-load)
- [4. Fuel](#4-fuel)
- [5. Ignition timing](#5-ignition-timing)
- [6. Knock control and IAM](#6-knock-control-and-iam)
- [7. Intake cams (AVCS)](#7-intake-cams-avcs)
- [8. Pedal, torque and throttle](#8-pedal-torque-and-throttle)
- [9. The second throttle calculation](#9-the-second-throttle-calculation)
- [10. Idle](#10-idle)
- [11. EGR, fans, alternator and limiters](#11-egr-fans-alternator-and-limiters)
- [12. Diagnostics and logging](#12-diagnostics-and-logging)
- [What to watch when you tune](#what-to-watch-when-you-tune)
- [What is simplified or unknown](#what-is-simplified-or-unknown)

## Reading this page

```mermaid
flowchart LR
    S(["sensor or input"]):::sensor --> T["table in ROM"]:::table --> V["calculation or variable"]:::calc --> O(["output"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

How sure a statement is:

| Mark | Meaning |
|---|---|
| `hardware` | seen on a real ECU |
| `emulator` | the original program did this in the emulator |
| `code` | read in the program only. A statement with no mark is also `code` |
| `guess` | an interpretation, not proven |

Addresses such as `0x0AEA0` are tables, constants or functions in the ROM. Six-digit addresses that start with `80`, such as `80B4F3`, are variables in RAM. Tables are listed in [maps.csv](../definitions/maps.csv), variables in [ram.csv](../definitions/ram.csv), functions in [functions.csv](../definitions/functions.csv).

"Stock" means the unmodified ROM. AT is the automatic gearbox, MT the manual one. One ROM serves both; an input pin selects the tables.

The program uses whole numbers only. In formulas `>> 8` means "divide by 256" and `a/128` means that 128 stands for 1.0.

## 1. Overview

```mermaid
flowchart LR
    MAF(["airflow sensor"]):::sensor --> LOAD["engine load<br/>g per revolution"]:::calc
    RPM(["crank and cam sensors"]):::sensor --> LOAD
    PED(["accelerator pedal"]):::sensor --> TQ["wanted opening<br/>and torque"]:::calc
    CC(["cruise control"]):::sensor --> TQ
    VDC(["stability control<br/>over CAN"]):::sensor --> TQ
    TQ --> THR(["throttle motor"]):::out
    IDL["idle air"]:::calc --> THR
    THR -. "air" .-> MAF
    LOAD --> FUEL["fuel"]:::calc --> INJ(["4 injectors"]):::out
    LOAD --> IGN["ignition timing"]:::calc --> COIL(["coils"]):::out
    LOAD --> CAM["cam target"]:::calc --> OCV(["cam oil valves"]):::out
    LOAD --> EGR["EGR target"]:::calc --> EV(["EGR valve"]):::out
    O2(["wideband and rear<br/>oxygen sensors"]):::sensor --> FUEL
    KNK(["knock sensor"]):::sensor --> KC["knock control<br/>and IAM"]:::calc --> IGN
    KC -- "IAM below 8" --> FUEL
    CAM -- "allowed or not" --> IGN
    EGR -- "open or closed" --> IGN
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Five things explain most of the behaviour:

1. **The pedal does not open the throttle directly.** It asks for an opening, the program turns that into torque, limits it, and turns it back into a throttle angle.
2. **That chain is calculated twice, with two copies of the tables.** Change one copy only and the ECU can switch the throttle motor off. See [section 9](#9-the-second-throttle-calculation).
3. **Fuel and timing follow engine load**, which comes from the airflow sensor. Manifold pressure does not make the load.
4. **There are four base timing maps**, not one. The EGR valve and the cam control decide which are used.
5. **IAM changes timing and fuel.** It scales the knock advance, and below 8 of 16 the program changes to a richer open loop map.

## 2. Start-up, tasks and checksums

### Memory

| Address | Contents |
|---|---|
| `0x00000-0x03FFF` | reset code and factory CAN loader |
| `0x04000-0x07FFF` | start-up, main loop, task list, checksum test |
| `0x08000-0x11FFF` | tables and constants |
| `0x12000-0x7FFFF` | program, second copy of the throttle tables (`0x7F116-0x7FEC4`), checksums, start word |
| `804000-80BFFF` | RAM. The stack starts at `80C000` and grows down |

More about the flash and the loader: [ecu.md](ecu.md).

### Start-up

```mermaid
flowchart TD
    A(["power on or reset"]):::sensor --> B{"start word 55AACC33<br/>at 0x7FFFC?"}:::calc
    B -- "no" --> L(["jump to 806000 in RAM<br/>nothing is there after power on"]):::out
    B -- "yes" --> C["0x4168: ports, timers,<br/>clear RAM"]:::calc
    C --> D["start CAN 0x78460<br/>copy options 0x8030<br/>read EEPROM 0x2E9B0"]:::calc
    D --> E["0x53FC, 0x6C60:<br/>first values, start the timers"]:::calc
    E --> F["main loop 0x6D8C<br/>counts up 804040"]:::calc
    F --> F
    I(["interrupts"]):::sensor -.-> F
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

In the emulator the main loop starts about 1 ms after reset. On a real ECU the pins change from their reset state about 40 ms after 12 V is switched on (`hardware`).

The main loop does no engine work. Everything runs in interrupts. All interrupts enter at `0x80`; the code there saves the registers, reads the source from register `800000` and calls the handler.

| Source | Handler | Job |
|---|---|---|
| timers TOP6 to TOP9 | `0x6DBC` | the 1 ms clock and the task list below |
| timer captures TIO4 to TIO7 | `0x18DD8`, `0x19180` | crank teeth, wheel 36-2-2-2, cylinder number |
| timers TOP0 to TOP5 | `0x27144` | end of charge and spark for the coils |
| timers TOU1, TOU2 | `0x1D240` | injector pulses |
| DMA | `0x3C764` | knock sensor samples ready |
| CAN | `0x796C8` | frames sent and received |
| serial port 0 | `0x3B7D4` | K-line |
| serial ports 1, 2, 3 | `0x4F660`, `0x3AD84` | other chips on the board (`guess`) |
| timer TOP10 | `0x29AC8` | not identified |

### The task list

Every millisecond `0x6DBC` moves a counter from 1 to 100 and reads a 16 bit word from the table `0x7B208`. Each bit starts one task, from the highest bit down. The start times are spread out, so the 10 ms tasks do not all fall into the same millisecond.

```mermaid
flowchart LR
    T(["timer, every 1 ms"]):::sensor --> C["counter 1 to 100<br/>804002"]:::calc
    C --> M["task words<br/>0x7B208"]:::table
    M --> P["tasks still to do<br/>804000"]:::calc
    P --> R["run the highest bit first,<br/>until none is left"]:::calc
    R --> Q{"did another tick<br/>arrive meanwhile?"}:::calc
    Q -- "yes" --> C
    Q -- "no" --> E(["back to the main loop"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

| Bit | Period | Task | Main jobs |
|---|---|---|---|
| `8000` | 1 ms | `0x70BC` | EEPROM write queue, serial communication, front sensor test |
| `4000` | 2 ms | `0x70E4` | throttle motor position, checksums in the background |
| `2000` | 4 ms | `0x711C` | airflow curve and manifold model, pedal sensor check |
| `1000` | 10 ms | `0x7134` | diagnostics, CAN and SSM services, stability control request |
| `0800` | 10 ms | `0x7198` | engine load, injection time, overrun cut |
| `0400` | 10 ms | `0x71C8` | driver demand and throttle target, supply voltages |
| `0200` | 10 ms | `0x71EC` | lambda sensor and heater, EGR target, fans |
| `0100` | 10 ms | `0x7254` | idle speed target, alternator |
| `0080` | 20 ms | `0x7290` | temperatures, battery voltage, lambda target, warm-up fuel |
| `0040` | 50 ms | `0x72C0` | warning lamp, SSM switches, cruise |
| `0020` | 50 ms | `0x7308` | fault bookkeeping |
| `0010` | 100 ms | `0x7320` | slow jobs, vehicle speed fault |

A second 1 ms timer drives the EGR stepper motor (`0x70A0`). Injection, ignition and knock detection do not use this list. They follow the crank.

If the tasks take longer than 1 ms, the missed ticks are counted in `804004` and done later. `804006` counts all ticks since the start and stops at 65535.

### Watchdog

An external circuit watches port P7.0. The program must toggle it; on a running ECU it changes about every 2 ms (`hardware`). A program that hangs is reset again and again. This is what a badly placed patch does, see [emulator.md](emulator.md).

### Checksums

```mermaid
flowchart TD
    T(["background task,<br/>every 2 ms"]):::sensor --> A["0x7368: next 526 words<br/>of the whole flash"]:::calc
    T --> B["0x757C: next 21 words<br/>of 0x6000-0x7FFF"]:::calc
    A --> C{"same as<br/>0x7FFF0, 0x7FFF4?"}:::table
    B --> D{"same as<br/>0x7FFE8, 0x7FFEC?"}:::table
    C -- "no" --> F["fault flags<br/>80B274, 804268"]:::calc
    D -- "no" --> F
    F --> G(["P0605"]):::out
    C -- "yes" --> H["start again"]:::calc
    D -- "yes" --> H
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Each test keeps two results: the sum and the XOR of all 32 bit words. The big one covers `0x00000-0x7FFEF` without the word at `0x10000`, the small one `0x6000-0x7FFF`. Both must match. `tools/fix_checksums.py` does the same calculation on a PC. A wrong checksum also clears one output pin (port 8) if no test tool has set `80B01A`. What that pin does is not known.

Code: `0x7338` (which test runs), `0x7368`, `0x7464`, `0x757C`, `0x75EC`.

## 3. Airflow and engine load

The MAF voltage goes through a 64 point curve and becomes the air flow through the sensor, in 1/300 g/s.
The program does not use this value for fuel directly. It keeps a small model of the intake manifold: the air from the sensor fills it, the engine empties it.
The air that leaves the model is the air that enters the cylinders. In steady running both flows are equal; when the throttle opens fast, the cylinder flow follows later.
Map `0x0B9EB` is part of this model. It says how well the engine empties the manifold at a given rpm and amount of stored air.
Load is cylinder air per engine revolution. A table by rpm (`0x0A9B8`) sets its upper limit.
Manifold pressure (MAP) is measured too, but in the stock setup it does not make the load. It selects the lambda target cell and a small pulse correction.

```mermaid
flowchart TD
    M(["MAF voltage<br/>AD1.5"]):::sensor --> OF["minus fading offset<br/>floor 80 counts"]:::calc
    OF --> T1["MAF curve<br/>0x0B880"]:::table
    T1 --> Q["air through the sensor<br/>805B60"]:::calc
    Q --> S["air stored in the manifold model<br/>805B5C"]:::calc
    IAT(["intake air temp."]):::sensor --> T3["temp. factors<br/>0x0B99B, 0x0B9DB"]:::table --> S
    N(["rpm"]):::sensor --> T2["filling map<br/>0x0B9EB"]:::table
    S --> T2
    T2 --> C["air into the cylinders<br/>805B62"]:::calc
    C --> S
    F["MAF fault: table<br/>0x0B91E rpm x throttle"]:::table --> C
    C --> L["load = air x half turn time<br/>8043CC"]:::calc
    N --> LIM["load limit<br/>0x0A9B8"]:::table --> L2["smaller value<br/>8043C8"]:::calc
    L --> L2
    L2 --> O(["load for fuel,<br/>ignition, AVCS"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Formulas, in order:

1. `805B54 = max(raw MAF - offset 805B50, 80)`. The offset starts at 22 counts and fades (x 65451/65536 each 4 ms, also table `0x0B983`).
2. `805B60 = curve 0x0B880[805B54]` (1/300 g/s).
3. `805B5C += (805B60 - 805B62) * 805B5A / 20803`, limits 0..43780.
4. `805B62 = 805B5C * ((805B6E * 805B6C * 1994) >> 16) / (804CBC >> 5)`. `804CBC` is an engine period.
5. `8043CC = ((804CB8 * 30333) >> 16) * 805B64 >> 14`, which equals load in g/rev x 1059.4. `804CB8` is the half turn time, `805B64` is a copy of `805B62`.
6. `8043C8 = min(8043CC, 804D40)`, `804D40 = table 0x0A9B8(rpm) * 16`. At 3000 rpm the limit is 2048 = 1.93 g/rev (`emulator`).

| Term | Sign | RAM | Table / constant |
|---|---|---|---|
| MAF raw, 10 bit | input | `805B66` | - |
| fading offset | - | `805B50` | `0x0B918`, `0x0B912`, `0x0B983` |
| air through the sensor | input of the model | `805B60` | `0x0B880` |
| stored air | state | `805B5C` | limit `0x0B900` |
| model gain | x | `805B5A` | `0x0B904`; `0x0B906` at standstill with closed throttle |
| gain by air temperature | x | `805B6D` | `0x0B99B` |
| gain for throttle steps | x | `805B6F` | `0x0B9AB` (opening), `0x0B9BB` then `0x0B9CB` (closing), else 128 = 1.0 |
| filling (rpm x stored air) | x | `805B6C` | `0x0B9EB` |
| filling by air temperature | x | `805B6E` | `0x0B9DB` |
| air into the cylinders | result | `805B62` (SSM copy `80B0AC` = `805B62` / 3) | - |
| load limit | min | `804D40` | `0x0A9B8` |
| load | result | `8043CC`, `8043C8` | - |

**Sensor faults**

- MAF fault (P0101, P0102 or P0103): `805B62 = table 0x0B91E(rpm, throttle) * 256`. The load is then calculated from it in the normal way (`code`, `emulator`).
- MAP normal: `8043E4 = [0x102B4] + [0x102B2] * raw / [0x102B0]`, unit 1/240 kPa. `8043F3` is the byte copy, x 0.533 kPa.
- MAP fault (P0107, P0108, or bit `0x10` of `80B191`): `8043E6 = table 0x102C2(rpm 804A86, throttle 804D0B) * 128 * 8043F2 / 64`. `8043F2` is 64 off idle and table `0x10302`(coolant) at idle.
  The fuel correction `805B8C` is then set to 1.0 (`code`, `emulator`).
- `0x14BCC` is **not** a substitute function. It stores the throttle history (`804CEC..804D00`). On a throttle fault it fills the history with the present value.

Code: `0x13394` (ADC), `0x133DC` (4 ms sequence), `0x13590` and `0x134B4` (offset), `0x139CC` (gain), `0x13BC8` (filling, fault value), `0x14054` (start value),
`0x1EC28` (load), `0x1EE08` (limit), `0x1ED78` (byte copies), `0x142E0` (MAP), `0x717F8` (P0102/P0103 test).

**Simplified or unknown:** why the MAF offset exists (sensor warm-up after ignition on is a `guess`), and the extra branch of it that depends on battery voltage.
`0x1EE84` can blend in a load from MAP (`8043C4`), but the constant `0x0E590` is 0, so it has no effect in stock.

## 4. Fuel

Number formats in this section: 16 bit corrections use `0x8000` = 1.0, byte corrections use `0x80` = 1.0. Injection times count in 4 µs. Lambda bytes are lambda x 128.

### Injection time

The base time is load times a lambda factor. Then two sums are multiplied into it.
The first sum adds lambda correction, enrichment and learned trim. The second sum adds the two big fuel maps, rpm x load and rpm x throttle.
So **the two fuel maps are added to each other, not multiplied**. The five corrections in the first sum are also added.
A small pressure correction is multiplied in. Each cylinder then gets its own trim and its own wall film term, and the injector dead time is added.
The dead time is a straight line in battery voltage. There is no dead time table.

```mermaid
flowchart TD
    L(["load 8043C8"]):::sensor --> B["base = load x (2 - lambda target)"]:::calc
    LT["lambda target<br/>see below"]:::calc --> B
    M1["rpm x load map<br/>0x0BBBC"]:::table --> SB["sum B<br/>maps added"]:::calc
    M2["rpm x throttle map<br/>0x0BEE8"]:::table --> SB
    LC["lambda correction 804872<br/>learned trim 804542"]:::calc --> SA["sum A<br/>corrections added"]:::calc
    EN["enrichment 80436C<br/>warm-up, after-start, tip-in"]:::calc --> SA
    B --> P["base x A x B x pressure<br/>804D20"]:::calc
    SA --> P
    SB --> P
    PR["pressure correction<br/>0x08D82"]:::table --> P
    P --> CY["per cylinder:<br/>trim and wall film"]:::calc
    V(["battery voltage"]):::sensor --> DT["dead time line<br/>804D44"]:::calc --> CY
    CY --> O(["injector pulse<br/>804D2C..804D32"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Formulas (`0x1E7EC`, then `0x1E5F0`), all with integer shifts:

```
A    = 804872 + 4*80436C + 256*804542 + 16*80485C + 128*80548C - 0x1C000     limits 0..0x3FFFF, 0x8000 = 1.0
B    = 805B7C + 805B80 - 0x2000                                             limits 0..0x4000,  0x2000 = 1.0
E    = min(A * B >> 13, 0x3FFFF)
base = min(8054DA * load >> 7, 0x2000)
804D20    = (base * 805B8C >> 15) * E >> 15
804D22[i] = 804D20 * 804858[i]/128 * 80509C[i]/128
pulse[i]  = (2*804D22[i] + deadtime + (8051BC[i]-0x8000)/2 + (8051C8[i]-0x8000)/2) * 804D3A/100      limits 400..65535 (x 4 us)
```

In plain words: `pulse = load x (2 - lambda) x pressure x (1 + sum of corrections) x (map1 + map2 - 1) x cylinder trim + wall film + dead time`.

| Term | Sign | RAM | Table / constant | Neutral value |
|---|---|---|---|---|
| load | x | `8043C8` (`8043CE` after some events) | - | - |
| lambda target factor, 2 - lambda | x | `8054DA` | `0x0E74D` (all 128) | 128 |
| fuel map rpm x load | + in B | `805B7C` | `0x0BBBC` x 64 | `0x2000` |
| fuel map rpm x throttle | + in B | `805B80` | `0x0BEE8` x 64; `0x0BD68` when the cams are not allowed | `0x2000` |
| lambda correction | + in A | `804872` | see closed loop | `0x8000` |
| enrichment | + in A | `80436C` | below | `0x2000` |
| learned trim | + in A | `804542` | learned cells | `0x80` |
| idle mixture | + in A | `80548C` | `0x0E3AE`, `0x0E3C7`, only at warm idle | `0x80` |
| unused correction | + in A | `80485C` | constants all `0x800` | `0x800` |
| manifold / atmospheric pressure | x | `805B8C` | `0x08D82` | `0x8000` |
| fixed cylinder trim | x | `804858..80485B` | all 128 in stock | 128 |
| learned cylinder trim | x | `80509C..80509F` | learned in `0x261A0`, limits 120..136 | 128 |
| wall film | + or - | `8051BC[i]` | `0x0D5E6` and others | `0x8000` |
| load change | + or - | `8051C8[i]` | limit `0x0D690` | `0x8000` |
| dead time | + | `804D44` | line, see below | - |

**Dead time (`0x1EF00`):** `804D44 = max(0, 523 - (Vbat * 527 >> 8))` x 4 us, Vbat in 0.08 V. That is about 2.09 ms minus 0.103 ms per volt: 1.06 ms at 10.0 V, 0.66 ms at 13.9 V (`emulator`).
The shortest pulse is 400 x 4 us = 1.6 ms and this includes the dead time.

**Lambda factor:** the code uses `2 - lambda`, not `1 / lambda`. A target of 0.75 gives x 1.25, not x 1.33. The closed loop has to add the rest.

**Pressure correction `805B8C`:** it rises with manifold pressure and falls with atmospheric pressure (`emulator`: 0.956 at MAP 36 kPa, 1.037 at 93 kPa).
This fits a fuel rail with constant pressure over atmosphere (`guess`).

#### Enrichment sum `80436C`

```
80436C = 0x2000 + ((2*warm-up + after-start + tip-in) * 804370 >> 2) + 32*(8054B0 + 8054CA + 8054D2) + 8059E6 + 805A0C + 2*805BA0
```

The upper limit is `0x0A820` in the first 45 s and `0x0A840` later. `804370` is 128, or table `0x0A862`(coolant) in one state.

| Part | RAM | Tables | How it works |
|---|---|---|---|
| warm-up | `8054D5` | `0x0E707`, `0x0E717`, `0x0E727`, `0x0E737` (coolant) | chosen by a state byte and start temperature; above 1200 rpm x 204/256 with a 24 step ramp |
| after-start | `805490` | values `0x0E3E4`, `0x0E424`, `0x0E464` (AT), `0x0E404`, `0x0E444`, `0x0E484` (MT); times `0x0E4A4..0x0E544` | three parts fade in a straight line; the **largest** one is used, they are not added |
| tip-in from idle | `8054BE` | `0x0E625..0x0E655`, times `0x0E59E..0x0E5FE` | starts when the idle flag goes off below 32 km/h; fades in a straight line |
| N to D | `8054CA` | `0x0E6AE`, `0x0E6BE` | automatic only |
| auxiliary load | `8054B0` | `0x0E584` | value 16 in the cold cells, 0 when warm |
| secondary air | `805BA0` | `0x0F2F6` x `0x0F33E` | only when the car has secondary air |

#### Wall film and fast throttle steps

- `0x22AC4` looks up a film amount from filtered load (`0x0D5E6`) and adds the **change** of it to each cylinder. Coolant tables scale and limit it (`0x0D7C6`, `0x0D666`, `0x0D676`).
- `0x23270` does the same with the change of filtered load. Both terms are positive when load rises and negative when it falls. They fade with each injection (`0x23C64`).
- On a very fast throttle opening, `0x23D48` and `0x23F50` ask for one extra injection between the normal ones (`0x1CBFC`).

#### Learned trim `804542` (`0x245B0`)

`trim = 80B46A (global) + cell 80B46B (rpm x load) - 128`

- Closed loop: limits 90..166 of 128 (-30 % to +30 %).
- Rich mode: for the first 292 passes the cell cannot make it leaner than the global trim. After that the total cannot go below 1.0.
- Learning runs only with coolant at 75 C or more, closed loop active and rich mode off. The global value stays inside 96..160 (+/- 25 %).

Code: `0x1E7EC`, `0x1E5F0` (pulse), `0x1F0BC`, `0x1F118` (maps), `0x22000` (lambda factor), `0x1640C` (pressure), `0x1EF00` (dead time), `0x1EFB4` (enrichment sum),
`0x1F17C` (warm-up), `0x1F294` (after-start), `0x1F5B0`, `0x1F944` (tip-in), `0x1FBDC` (N to D), `0x1FB24` (auxiliary), `0x224FC` (secondary air), `0x22124`, `0x222C8`,
`0x227E4`, `0x22AC4`, `0x23270` (wall film), `0x21810` (cylinder cut), `0x245B0`, `0x2416C`, `0x24B5C`, `0x2496C` (learning), `0x261A0` (cylinder trim).

**Simplified or unknown:** the exact pressure formula (`0x16778`, `0x166E4`, `0x16734`, `0x1680C` are math helpers) was not traced. Enrichment parts `0x1FDE8`, `0x1FEA8` and `0x20054` look unused in stock.
The meaning of `8059E6` and `805A0C` was not traced. The wall film formula is described, not written out.

### Lambda target in open loop

There are three target maps with the same axes, rpm x manifold pressure. Only one is used at a time.
If the cam control (AVCS) is not allowed, for example with a cold engine, the first map is used. After that only the learned knock value IAM decides: **below 8/16 the richer map `0x0C3C9` is used, from 8/16 the normal map `0x0C549`**.
This is a hard switch. There is no blending, no hysteresis and no separate knock flag in this function.
A second path makes the target richer when the engine overheats at high throttle. The richer of the two targets wins.
The target is used only in "rich mode". Outside rich mode the closed loop has its own target near lambda 1.0.

```mermaid
flowchart TD
    N(["rpm"]):::sensor --> SEL["map lookup<br/>804896"]:::calc
    P(["manifold pressure"]):::sensor --> SEL
    FS["AVCS not allowed<br/>805C82, 805C83"]:::calc --> CH["choose the map"]:::calc
    IAM["IAM 80B4F3<br/>limit 0x0C72A = 8"]:::calc --> CH
    CH --> A1["no AVCS 0x0C249"]:::table --> SEL
    CH --> A2["IAM low 0x0C3C9"]:::table --> SEL
    CH --> A3["normal 0x0C549"]:::table --> SEL
    T(["coolant, throttle"]):::sensor --> OH["overheat target<br/>804894"]:::calc
    TH["throttle limit<br/>0x0C233 by rpm"]:::table --> OH
    SEL --> MIN["richer one wins<br/>804897"]:::calc
    OH --> MIN
    MIN --> RM["rich mode on?<br/>805D0F"]:::calc
    RM --> O(["target 804893, 804A98"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Order of the choice (`0x69818..0x69870`, checked in the disassembly):

| Test | Map |
|---|---|
| `805C82` or `805C83` set (AVCS not allowed) | `0x0C249` |
| else IAM `80B4F3` < 8 | `0x0C3C9` |
| else | `0x0C549` |

Stock example at 4500 rpm and 93 kPa (`emulator`): normal 110 (0.86), IAM low 102 (0.80), no AVCS 111 (0.87).

| Term | How it combines | RAM | Table / constant |
|---|---|---|---|
| map target | min | `804896` | `0x0C249`, `0x0C3C9`, `0x0C549` |
| overheat target | min | `804894` | `0x0C247` = 116 from 106 C, `0x0C248` = 106 from 108 C |
| throttle limit for overheat | condition | `804895` | `0x0C233`(rpm), hysteresis 4 |
| rich mode limit | condition | `804897` <= 123 | `0x0C6F3` |
| pedal limit for rich mode | condition | `8055EC` | `0x0C6FD`(coolant), hysteresis 4 |
| rpm limit for rich mode | condition | `804A86` | `0x0C706` = 4200 rpm, hysteresis 100 |
| final target byte | result | `804893` | - |
| target for the controller | result | `804A98` = `804893` x 512 - `0x8000` | limits `0x081E8`, `0x081E6` |

- Overheat enrichment also needs 30 s of run time. It goes off 2 C below its switch point.
- Rich mode needs: target at or below 123 (0.96) AND (pedal at or above its limit OR rpm at or above 4200 OR overheat active). There is no entry delay in stock.
- Below 4000 rpm the target can fall by only 1/128 per 20 ms while `80B0C0` is above 0.
- Rich mode does not switch the lambda controller off. When the wideband loop is active the controller works **to the rich target** (`code`, `emulator`).

Code: `0x696D4` (target), `0x50B1C` (pedal value `8055EC`), `0x685F8` (limits of the target), `0x22000` (factor for the base time).

**Simplified or unknown:** the exact physical meaning of `8055EC` (pedal side value) and of `80B0C0`.

### Closed loop

The front wideband signal goes through a curve and a light filter and becomes measured lambda.
The controller compares it with the target and makes a proportional, an integral and a derivative part. They are added.
The result can change the fuel by -29.7 % to +37.5 %. Shortly after a cold start the limits are narrower.
The learned trim slowly takes over the constant part of the correction.

```mermaid
flowchart TD
    W(["wideband signal<br/>AD1.3"]):::sensor --> C1["sensor curve<br/>0x08252"]:::table --> LM["measured lambda<br/>804A90"]:::calc
    CO(["coolant, run time,<br/>sensor ready"]):::sensor --> EN["loop allowed<br/>805CE6"]:::calc
    TB["base target<br/>0x081EC, 0x0820C, idle 0x08128, 0x08148"]:::table --> TG["target<br/>804A98"]:::calc
    RM["rich mode target<br/>804893"]:::calc --> TG
    RO(["rear sensor"]):::sensor --> RT["slow trim<br/>804876"]:::calc --> TG
    LM --> PID["P + I + D"]:::calc
    TG --> PID
    EN --> PID
    PID --> LI["limits<br/>0x0C0F4, 0x0C0F6"]:::calc --> O(["lambda correction<br/>804872"]):::out
    O --> LE["learned trim<br/>80B46A + cells"]:::calc
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

`804872 = 804ADE (I) + 804880 (P) + 804AEE (D) - 0x10000`, limits 45056 and 23040. Lambda of `804A90` and `804A98` is (x + `0x8000`) / `0x10000`.

| Term | Sign | RAM | Table / constant |
|---|---|---|---|
| measured lambda | input | `804A9A` raw, `804A90` filtered | `0x08252`, X = (`8042B0` - 190) x 1.6 |
| base target | + | `804AE4` | `0x081EC`, `0x0820C`, at idle `0x08128`, `0x08148` (coolant) |
| small target offsets | + | `804AC8`, `804ACA`, `804ACC`, `804ACE`, `804AF6` | 0 or neutral in my runs |
| rear sensor trim | - | `804AF0` from `804876`, x 640/8192 | - |
| integral / proportional / derivative | + | `804ADE` / `804880` / `804AEE` | gain blocks `0x09838`, `0x09B10` (AT / MT) |

Outside rich mode the target stays inside lambda 0.90..1.10.

The loop is allowed (`805CE6` = 1) when all of these are true:

- the starter is off;
- the start delay has passed: 17.5 s if the start coolant was below 60 C, else 3 s, plus `80510C` x 0.5 s;
- the sensor is ready (bit `0x10` of `804121`);
- the raw signal is inside 72..930 counts for 4 passes in a row.

The coolant limit for entry (`0x0C228`) is 0 in stock, so there is no useful minimum temperature. Otherwise `804872` = `0x8000`.
`0x669B0` can still hold the correction at a fixed value (`805CEC` = 1) in special states.

The rear sensor makes the slow trim `804876` (`0x65540`). It is frozen or reset in nine different states, for example rich mode or a large wall film term.
**`0x69C4C` is not the rear sensor trim.** It converts the target when the secondary air pump blows extra air into the exhaust.

Code: `0x15AA0`, `0x15B0C` (sensor), `0x66600` (entry), `0x66CDC` (timers), `0x669B0` (fixed states), `0x67020` (target and controller), `0x65C58` (sum and limits),
`0x65540` (rear trim), `0x69C4C`, `0x6A190` (target with secondary air), `0x2496C`, `0x24B5C`, `0x252CC` (learning).

**Simplified or unknown:** PID gains, the full list of states in `0x669B0`, and how the rear voltage becomes the steps of `804876`.

### Cranking

While the engine is cranked, the pulse comes from coolant tables, not from load.
There are two values: `80438C` for the first shots (while `80517B` = 0; "cylinder order not known yet" is a `guess`), and `80438A` for normal cranking injection.
`80438A` is full for about 4 s and then fades to zero. It fades at once after 16 crank events above 500 rpm.
The injection code uses the **larger** of the cranking pulse and the normal pulse, so the change to normal running has no gap.
With the throttle wide open the cranking fuel is zero (flood clear).

```mermaid
flowchart TD
    CT(["coolant"]):::sensor --> T1["cranking tables<br/>0x0D09C..0x0D1FC"]:::table
    AT(["intake air temp."]):::sensor --> T2["0x0D504"]:::table
    N(["rpm"]):::sensor --> T3["0x0D272..0x0D2BA"]:::table
    T1 --> C["cranking value<br/>80438A, 80438C"]:::calc
    T2 --> C
    T3 --> C
    PR["pressure correction<br/>805B8C"]:::calc --> C
    TM["time and crank events"]:::calc --> FD["fade 80438E"]:::calc --> C
    TH(["throttle wide open"]):::sensor --> Z["flood clear: 0"]:::calc --> C
    NP["normal pulse<br/>804D2C"]:::calc --> MX["larger one"]:::calc
    C --> MX
    MX --> O(["injectors"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

`80438A = 804386 * fade * (804854 + 128)/256 * 804393/255 * 805B8C * 8054B4/128 * 804394/128`. `80438C` is the same with `804388` and without the fade and `804394`. Injection uses 2 x value x 4 us.

| Term | Sign | RAM | Table / constant |
|---|---|---|---|
| coolant value | x | `804386`, `804388` | `0x0D09C..0x0D1FC`, by gearbox and variant `80B4FF` |
| fade | x | `80438E` | start 200 ticks (`0x0D21E`), slope `0x0D231`, 16 events (`0x0D230`) |
| intake air temperature | x | `804854` | `0x0D504` |
| rpm | x | `804393` | `0x0D272..0x0D2BA`, chosen by coolant and throttle |
| flood clear | sets 0 | bit `0x20` of `804115` | throttle >= 114 (`0x0A9B5`) |

Code: `0x1DEF8`, `0x1E038`, `0x1E1BC`, `0x1E2D0`, `0x1E418`, `0x1E5BC` (values), `0x1A2D0`, `0x1A5F0`, `0x1ABF4` and its three copies `0x1B37C`, `0x1BB30`, `0x1C2E4` (injection).

### Overrun cut

Fuel is cut when the driver lifts off and rpm is high enough. The cut and resume limits come from coolant tables, so a cold engine keeps its fuel longer.
The cut goes cylinder by cylinder, with a pattern for each gear, and the resume is also stepped. The cut does **not** change the calculated pulse `804D2C`.
It sets flags for each cylinder, and the injection code then sends only the dead time, which gives no fuel.

```mermaid
flowchart TD
    CT(["coolant"]):::sensor --> T1["cut rpm<br/>0x0D33F AT, 0x0D34F MT"]:::table --> A["cut limit 80443D"]:::calc
    CT --> T2["resume rpm<br/>0x0D35F AT, 0x0D36F MT"]:::table --> B["resume limit 804441"]:::calc
    OF["offsets: standing,<br/>auxiliary load"]:::calc --> A
    OF --> B
    ID(["idle flag"]):::sensor --> C["cut state<br/>805C92"]:::calc
    N(["rpm"]):::sensor --> C
    A --> C
    B --> C
    G(["gear"]):::sensor --> D["delay and cylinder pattern<br/>0x0D37F..0x0D3AB"]:::table --> C
    C --> O(["cylinder flags:<br/>pulse = dead time only"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

| Item | RAM | Table / constant | Stock value |
|---|---|---|---|
| cut rpm | `80443D` | `0x0D33F` / `0x0D34F` x 25 rpm | 3800 cold, 1350 hot |
| resume rpm | `804441` | `0x0D35F` (AT) / `0x0D36F` (MT) x 25 rpm | 3500 cold, 1100 (AT) or 1200 (MT) hot |
| offset at standstill | `80443B`, `804446` | 0x0D32D.., 0x0D33C.. | + 400 rpm |
| delay before the cut | `804439` | rpm tables per gear (`0x0D40A..0x0D44E`) x coolant `0x0D46A` | - |
| lowest speed, if the car moves | `804DDB` | `0x0D330` | 20 km/h |
| time with open throttle since start | `80443C` | 100 passes | 1 s |

Cut starts when: idle flag on, throttle was open for at least 1 s in total since start, `804438` has passed its limit, speed is 0 or at least 20 km/h, and rpm >= `80443D`.
It ends when the idle flag goes off or rpm < `804441`.

Code: `0x20274` (cut and resume), `0x1A9B8` (cylinder flags), `0x21810` (number of active cylinders), `0x1ABF4` (pulse = dead time).

**Simplified or unknown:** extra conditions for automatic cars (`80412E`, `80413B`, `805385`) and the exact cylinder patterns.

## 5. Ignition timing

`degrees BTDC = (raw - 80) × 45 / 128`. One count is 0.35°. Corrections use the same step without the offset of 80, or with an offset of 128 where noted.

The program keeps two base maps and reads both at every calculation (`code`). Map A is for a closed EGR valve, map B for an open EGR valve. The result moves from A to B with the EGR correction factor. A second pair of maps is used when the cam control (AVCS) of a bank is not allowed, for example with a cold engine or a fault. Then all corrections are added in whole counts. Idle has its own base timing and its own sum. At the end the value is limited, rounded to whole degrees and given to the coil timers.

```mermaid
flowchart TD
    IN(["engine load, rpm"]):::sensor --> MA["Base Timing A, EGR closed<br/>0x0AEA0, no AVCS 0x0B020"]:::table
    IN --> MB["Base Timing B, EGR open<br/>0x0B1A0, no AVCS 0x0B320"]:::table
    EG(["EGR valve state<br/>and correction"]):::sensor --> BL
    MA --> BL["blend, factor 0x0B744<br/>rise max 10.2° per step"]:::calc
    MB --> BL
    BL --> SUM["normal sum<br/>0x4A01C"]:::calc
    CO["intake air 0x0AD96<br/>coolant 0x0B720"]:::table --> SUM
    RT["other corrections,<br/>see the table below"]:::table --> SUM
    KC["knock advance × IAM,<br/>fine learning, feedback"]:::calc --> SUM
    ID["idle base by rpm<br/>0x0ADE0, 0x0ADF0"]:::table --> IS["idle sum<br/>rpm control 0x0B646"]:::calc
    SUM --> LM["limits<br/>-14.4° to +49.9°"]:::table
    IS --> LM
    LM --> OUT(["final timing<br/>805EA4, 805EA5"]):::out --> COIL(["coil timers<br/>dwell 0x0B758"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Code: base maps `0x4A594`, EGR blend `0x499C0`, final sum and limits `0x4A01C`, idle sum `0x49740`, order of calls `0x49710` (from crank task `0x19B0C`), coil timers `0x26640`, dwell `0x4CD64`.

### Which base map

| `805EA3` | AVCS | EGR valve | Base map | Knock advance map |
|---|---|---|---|---|
| 0 | allowed on both banks | closed | A `0x0AEA0` | `0x0A05A` AT, `0x0A1DA` MT |
| 1 | not allowed on one or both | closed | A `0x0B020` | `0x0A35A` |
| 2 | allowed on both banks | open | B `0x0B1A0` | `0x0A4DA` |
| 3 | not allowed on one or both | open | B `0x0B320` | `0x0A65A` |

All `code`; rows 0, 1 also `emulator`. "AVCS not allowed" is `805C82` or `805C83`; "EGR open" is `805D2E`.

- Both maps are always read: A into `805EA1`, B into `805EA0`.
- `mix = A + (B - A) × 805F00 / 128`, never above B. `805F00` (0 to 128) comes from `0x0B744` by the EGR correction `8050C8`. With the EGR valve closed the result is A. With the valve open it is `mix` (`code`, `emulator`).
- The base `805F02` follows this value. It may rise at most 29 counts (10.2°) per step (`0x0B754`). It falls at once (`0x0B755` = 255). During the EGR test (`8050CF`) there is no smoothing.
- `805EA2` is the plain map chosen by `805D2E`. It is used for the tip-in retard and the knock advance, not for the sum.
- Stock range of the four maps: raw 58 to 208, which is -7.7° to +45.0°.
- The pairs are not simple copies. A and its no-AVCS version differ in 126 of 384 cells. The no-AVCS version of B is almost the same as the **normal** map A (3 cells differ). A tuner must check all four.

### The final sum, normal driving

In counts, signs as in the code. Used when the idle flag (`805F1E` bit `0x10`) and `805D03` are both 0.

```
t = 805E6C + 805E7C + 805EFC + 805E74 + (805EBF - 128)
  - 805EF4/256 - 805EF2 - 8054EC - 8042E0/90
  + (805E77[cylinder] - 128) + 805F02

if the knock sensor circuit is good (80484C = 0) and bits 0x30 of 0x08008 are clear:
t = t - 8042E2 × 128/45 + 8042C7 × 128/45 + 8042C5 × 32/45
```

| Term | RAM | Sign | Where it comes from |
|---|---|---|---|
| base timing | `805F02` | + | maps above |
| intake air temperature | `805E6C` | + (0 or negative) | `0x0AD96`, 0 to -5 counts (-1.8°), only from 66.7 kPa manifold pressure (`0x0AD94`) |
| learned retard | `805E7C` | + (0 or negative) | -(`80B54A`, 0 to 5) degrees. `0x4D0BC`. What teaches `80B54A` is not traced |
| coolant temperature | `805EFC` | + | `0x0B720`: +13.0° at -40 °C, +3.2° at 20 °C, 0 from 60 °C. Starts after the engine reached 1000 rpm once |
| spare table | `805E74` | + | `0x0ADA8`, `0x0ADAE`, all zero in stock |
| rpm damping | `805EBF` | + (128 = 0) | `0x0B5AE`, `0x0B5C0`: +4.2° to -4.6°, works only at idle |
| fuel coming back after a cut | `805EF4` / 256 | - | start value `805EF6` from `0x0B70D` AT or `0x0B715` MT by coolant, up to 13°; then 455/256 count (0.62°) less at each engine event (`0x0B70A`, `0x4A4C0`) |
| throttle opening, driving off | `805EF2` | - | `0x0B690`, `0x0B6EE`, `0x0B6F6`; at most 40 counts MT, 43 AT (14.1°, 15.1°) |
| gear change (AT) | `8054EC` | - | `0x0B7C0` to `0x0B7C3`: 4.9°, 9.8°, 15.1°, 20.0° for request level 2 to 5 |
| knock feedback | `8042E0` / 90 | - | see [section 6](#6-knock-control-and-iam) |
| cylinder offset | `805E78` to `805E7B` | + (128 = 0) | `0x08745` to `0x08750`, all 0° in stock |
| spare knock term | `8042E2` | - | `0x0A7EE`, 0 in stock |
| knock advance × IAM | `8042C7` | + | see [section 6](#6-knock-control-and-iam), whole degrees |
| fine knock learning | `8042C5` | + or - | see [section 6](#6-knock-control-and-iam), 0.25° per count |

The emulator agrees with this sum in every normal driving run, see [software-checks.md](software-checks.md).

After the sum:

1. MT only: surge damper `805C3D` (up to -15°, `0x4B09C`, `0x4B328`, tables `0x0C068` to `0x0C0F2`). When it is active the change is limited to ±15° against the previous value (`code`, not seen active).
2. If the electronic throttle is not working and (idle, or `805C80`, or `80414D` bit `0x40`): -56 counts (-19.7°, `0x0B4CC` = 20) (`code`, `emulator`).
3. With catalyst heating active, not below `0x0B4CD` (raw 0 in stock, so no effect).
4. Lower limit `805E8F` = 39 (-14.4°, `0x0B4CA` and `0x0B4CB`, below and above 6000 rpm). Upper limit `805E8E` = 222 (+49.9°, `0x0AE80`).
5. Result `805EA4` (raw) and `805EA5` (whole degrees). The coils use the **whole degrees**.

Just after leaving idle the upper limit can be lower: `0x0AE4E` to `0x0AE72`, for example 109 (+10.2°), by gear and gearbox. When rpm has risen about 30 rpm it climbs back to 222 quickly (`0x49CF0`, `code`).

### The final sum at idle

```
805EE4 = 805E80 + 805EFD - 805EF4/256 - 805EC4        (0 to 255, 0x49740)
t = 805EE4 + 805E6C + 805E7C + (805EBF - 128) + (805ED5 - 128) - 805EAE
```

| Term | RAM | Sign | Where it comes from |
|---|---|---|---|
| idle base | `805E80` | + | `0x0ADE0` AT, `0x0ADF0` MT, `0x0AE10` AT in gear, `0x0ADC0` when `805CC5` is set; follows by 5 counts (1.8°) per step |
| coolant, idle version | `805EFD` | + | `0x0B730`, up to +9.8° |
| fuel coming back after a cut | `805EF4` / 256 | - | as above |
| idle load retard | `805EC4` | - | `0x0B5CC`, `0x0B5DC` all zero; `0x0B5FD`, `0x0B60D` up to 12.7° when `805CF4` = 1 |
| idle speed control | `805ED5` | + (128 = 0) | rpm too low `0x0B646` up to +3.2°, too high `0x0B656` down to -2.1° |
| catalyst heating | `805EAE` | - | up to 29 counts (10.2°) |

- The knock advance, the fine learning and the knock feedback are **not** in the idle sum (`code`).
- A term per cylinder, `805097` and up × 128/45, is added at idle if `80410C` bit 3 is set (`code`, not seen active).
- Catalyst heating works for a start with coolant from -15 to 40 °C, with the car standing. It acts from a start time (`0x0B4D4` AT: 15 s for the colder starts, else 210 s; `0x0B4E4` MT: 210 s) until 500 s after the start (`0x0B4F4`, `0x0B504`) (`code`).

### Special cases

| Case | What the timing is | Mark |
|---|---|---|
| cranking, `805D7D` = 0 | fixed 10° from `0x0A7FE`, charge starts at 70° BTDC, all in `0x26640` | `code` |
| `805D03` ≠ 0 | short sum: `805F02 + 805E6C + 805EFC - 8042E0/90 + cylinder + KCA × IAM`. No fine learning, no retards. The meaning of `805D03` is not traced | `code`, `emulator` |
| MT jerk damping, `804175` bit 0 and idle | everything is replaced by `805500`, an absolute angle. Its stock tables `0x0B7FA`, `0x0B80A` are 0, so 0° BTDC | `code` |

### Dwell

`805F06` = table `0x0B758` by rpm and battery voltage (8 to 16 V). `dwell 805F04 = min(805F06 × 16, 3/4 of the time for half a turn)`, unit 4 µs. So one table count is 64 µs. At 14 V the table gives 4.6 ms at low rpm, 4.3 ms at 2000 rpm and 2.4 ms at 8000 rpm. The emulator gave 4.35 ms at 13.9 V and 5.5 ms at 10.2 V.

### Simplified or unknown

- `805D03`, `805CC5`, `805CF4` and the source of `80B54A` are not traced. `805CC5` looks like the air conditioning, `805CF4` like AT in gear (`guess`).
- The four factors of the catalyst heating and of the tip-in retard are read, but their dynamic was not run in the emulator.
- In the emulator the electronic throttle is always in fail-safe. So the idle runs contain the -19.7° step.

## 6. Knock control and IAM

The program looks for knock only above a minimum load and from 800 rpm. For each cylinder it samples the knock sensor in a window of 30° of crank angle. It turns the samples into frequency bands and compares the two strongest bands with the learned background noise of that cylinder. If the ratio is above a limit, this is knock. The answer depends on the conditions: with a warm engine in the learning range the knock teaches IAM first, and later the fine table. Outside this range the program only takes timing away for a short time (feedback).

```mermaid
flowchart TD
    K(["knock sensor<br/>AD0.7, AD0.8"]):::sensor --> W["window of 30°<br/>min. load 0x0A9A8"]:::table --> F["8 frequency bands<br/>0x3D8F0"]:::calc
    F --> CMP{"two strongest bands<br/>/ background above 4.5 to 9<br/>(0x0A904 to 0x0A964)?"}:::table
    CMP -- "knock" --> Z{"warm and in the<br/>learning range?"}:::calc
    Z -- "no" --> FB["feedback -1.5° per knock<br/>limit -8°, 8042E0"]:::calc
    Z -- "yes, first" --> IAM["IAM 0 to 16<br/>80B4F3"]:::calc
    Z -- "yes, later" --> FI["fine learning, 8 × 8 cells<br/>80B414, 80B3D4"]:::calc
    MX["Knock Correction Advance Max<br/>0x0A05A to 0x0A65A"]:::table --> X["advance × IAM / 16<br/>8042C7"]:::calc
    IAM --> X
    X --> SUM["ignition sum"]:::calc
    FI --> SUM
    FB --> SUM
    SUM --> IGN(["ignition timing"]):::out
    IAM -- "below 8" --> OL(["richer open loop<br/>map 0x0C3C9"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Code: conditions `0x3C920`, window start `0x3CC18`, bands `0x3D8F0`, `0x3E664`, decision `0x3CF0C`, background `0x3D518`, sensor fault and flags `0x3D79C`, feedback `0x27250` and `0x27C44`, IAM `0x27760` (up) and `0x277E4` (down), fine learning `0x27850` and `0x27A0C`, maximum advance `0x27E94`, multiplication `0x28000`.

### Finding knock

- Minimum load `0x0A9A8`: 0.57 to 0.82 g/rev by rpm. Minimum 800 rpm (`0x0A99D`). `code`
- The window starts about 10° after TDC and is 30° long (`0x0A985`, `0x0A984`). `code`, start delay `emulator`
- Two ADC inputs carry the signal, AD0.7 and AD0.8. The change is at 4000 rpm (`0x0A99B`). They look like two gains (`guess`). AD0.5 checks the sensor circuit. `code`
- The bands are bins 5 to 12 of a 32-point transform, about 7 to 16.5 kHz if the timer tick is 0.1 µs. The two highest are masked by `0x0A996`. `code`, the kHz values `guess`
- `ratio = band / background × 256`. The two strongest ratios are added (`804828` per cylinder) and compared with `0x0A904`, `0x0A924`, `0x0A944`, `0x0A964` (one table per cylinder, by rpm, 1152 to 2304). `805D40` = 1 means knock. `804845` ≥ 2 makes the learning step double. `code`
- Background: new = 1/4 signal + 3/4 old. It does not change on knock. The tables `0x0A884` to `0x0A8E4` are its lowest allowed value. `code`

### Three answers

| Mechanism | Code | RAM | Reaction | Range |
|---|---|---|---|---|
| feedback | `0x27250` | `8042E0`, 1/256° | -1.5° per knock, +1° back every 1.5 s | 0 to -8° |
| fine learning | `0x27850` | `80B414` EGR closed, `80B3D4` EGR open, 0.25° | -1° per knock, +0.25° every 1.5 s without knock | -10.25° to +9°, and never more than the advance that IAM has taken away |
| IAM | `0x27760`, `0x277E4` | `80B4F3`, step `80B45A` | first step 4, halved at each change of direction | 0 to 16 |

- IAM is `80B4F3`, a whole number from 0 to 16. The factor is IAM / 16. After a reset it is 8 and the step is 4 (`0x0A7E0`, `0x0A7DE`). `code`
- IAM goes up after 128 engine events without knock (`0x0A04A`). It goes down on knock. Learning ends (`805D0A` = 1) when the step is 1 or less, or when IAM has reached 0 or 16 twice. After that only the fine table learns. `code`, in part `emulator`
- IAM learning range: 1200 to 4000 rpm, load 0.63 to 1.27 g/rev, and at least 5° in the maximum advance map. Fine learning range: 1000 to 6000 rpm, load 0.66 to 1.27 g/rev. Coolant 80 °C or more. The load is `8042C9` × 0.0302. `code`; in the emulator the IAM range was left between 1.18 and 1.23 g/rev, which fits the limit with its hysteresis of 2 counts
- Fine cells: 8 rpm columns (borders 1000, 2000, 2500, 3300, 3800, 4600, 5400, 6000) and 8 load rows (`0x0A026`, `0x0A019`). `code`
- If the fine value is larger than 5° and also large against the maximum advance, IAM learning starts again: IAM = 8, step 4, both fine tables cleared (`0x27B04`). `code`
- Feedback does **not** grow while learning is possible. In the emulator with constant knock it went 7°, 5°, 4° at 2.5, 5.5 and 7 s, so it only recovered. With coolant at 65 °C it went to 8° and stayed there. `emulator`
- Knock sensor circuit fault: feedback is fixed at 8° (`0x0A7EC`), IAM goes to 0, and the advance and fine terms are left out of the sum. `code`, `emulator`

### Maximum knock advance

- `8042CC` = map value in **whole degrees**, 0 to 17 in stock. `8042C7 = 8042CC × IAM / 16`, cut to a whole degree. `code`, `emulator`
- The map is chosen by `805EA3` and the gearbox, see the table in [section 5](#5-ignition-timing).
- Stock: `0x0A05A`, `0x0A1DA` and `0x0A65A` are identical. `0x0A4DA` differs in 25 cells, `0x0A35A` in 121 cells.
- With IAM = 16 the whole map is added to the base timing.

### IAM and fuel

IAM also changes the open loop mixture (`0x696D4`). It is a switch, not a blend: below 8 (`0x0C72A`) the program uses lambda map `0x0C3C9`, from 8 up it uses `0x0C549`. If AVCS is not allowed it uses `0x0C249` and IAM does not matter. In the emulator at 5200 rpm and high manifold pressure the map value was 102 (lambda 0.80) with IAM = 7 and 110 (lambda 0.86) with IAM = 8. `code`, `emulator`

### Simplified or unknown

- The emulator has no knock signal. Knock was made by holding `805D40` = 1. The band filter and the thresholds are only read in code.
- The list of conditions that stop learning is long (load change, gear change, EGR test, faults, `805D03`). Not every flag has a known meaning.

## 7. Intake cams (AVCS)

Two target maps are read by rpm and load. Map 1 is for a cold engine, map 2 for a warm one. Between 10 and 70 °C coolant the program blends them. Each bank has its own angle measurement, its own control and its own oil control valve. The controller calculates a target **current** for the valve. A second, faster loop changes the duty until the measured current is right. The current that holds the cam still is learned and saved.

```mermaid
flowchart TD
    IN(["engine load, rpm"]):::sensor --> C1["target map 1, cold<br/>0x0891A"]:::table
    IN --> C2["target map 2, warm<br/>0x08A9A"]:::table
    CT(["coolant temperature"]):::sensor --> SEL
    C1 --> SEL["blend from 10 to 70 °C<br/>0x08C84, 0x08D4A"]:::calc
    C2 --> SEL
    SEL --> TG["target angle<br/>left 805B0A, right 805B0B"]:::calc
    TG --> ER["angle error per bank<br/>805A34, 805A36"]:::calc
    ACT(["cam sensors<br/>805A70, 805A72"]):::sensor --> ER
    ER --> PD["error and speed terms<br/>0x08D0B, 0x08CFB, 0x08C3B"]:::table --> CUR["target current<br/>805AC8, 805ACA"]:::calc
    H["learned holding current<br/>80B554, 80B555"]:::calc --> CUR
    CUR --> PI["current control<br/>1 to 99 % duty"]:::calc --> V(["oil control valves"]):::out
    V -. "cams move" .-> ACT
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

Code: target `0x6C0E0` (per bank from `0x6BED0`, `0x6BFD8`), final target `0x6BC14`, permission `0x6B3DC`, controller `0x6C1E0`, current and duty `0x6CBCC`, holding current learning `0x6D7EC`, cam angle `0x6AFBC` (right) and `0x6B0FC` (left).

### Target

`target = map1 + (map2 - map1) × (T - 10 °C) / 60`, map 2 alone above 70 °C, map 1 alone at 10 °C. Map values are raw - 128 degrees of cam advance. `code`; the blend and map 2 `emulator`

| Term | RAM | Sign | Where it comes from |
|---|---|---|---|
| map target | `805B1C` left, `805B1D` right | + | `0x0891A`, `0x08A9A` |
| coolant offset | `805B1A`, `805B1B` | + | `0x08C4D`, `0x08C5D`, all zero in stock |
| final target | `805B0A`, `805B0B` | = | SSM `80B165`, `80B166` (raw - 50) |

- Map 1 is 0° in all cells but three (50° at 7200 to 7600 rpm, lowest load). Map 2 is 0 to 48°.
- The full load override is dead in stock. It would use the last load column when the throttle is above `0x08CDC`, but it needs coolant above 204 °C (`0x08D61` = 254) and all of `0x08CDC` is 255.
- The target is 0 in neutral, for MT also when the car stands, and when the other bank has failed. `code`; neutral `emulator`

### Control

| Term | RAM left, right | Sign | Where it comes from |
|---|---|---|---|
| holding current | `80B554`, `80B555` | + | learned, limits 25 to 90 (100 to 360 mA, `0x08C85`, `0x08C86`) |
| error and speed term | `805B18`, `805B19` | + | `805A9C`, `805A9E` through `0x08C3B` |
| extra term | `805B39`, `805B3A` | - | not traced, 0 in the runs |
| target current | `805AC8`, `805ACA` | = | unit 4 mA |

- `805A9C` is the sum of the angle error × `0x08D0B` (rpm) × `0x08D34` (coolant) and the change of the error × `0x08CFB` × `0x08D24`, with a factor that balances the two banks. `code`
- Duty = PI control of target minus measured current (`805AC4`, `805AC6`), × 14 V / battery voltage, limited to 1 to 99 %. Output: left TOU2_0, right TOU2_1. SSM shows duty in `80B16F`, `80B170` and current in `80B171`, `80B172`. `code`
- Without permission the target current is a small fixed value. Cleaning pulses of 1000 mA exist (`805C84`, `805C85`). `code`
- Permission (`0x6B3DC`) needs among other things coolant above 20 °C (off again at 10 °C), an rpm range and no cam or valve fault. In the emulator the left bank was allowed only with a time since start above 254 (`0x08CFA`, about 25 s); the code has other ways too. `code`, `emulator`

### Simplified or unknown

- The emulator has no coil current model, so the duty stays at its limit there. The current loop is code only.
- In the runs only the left bank went into closed control (error -1.0° with target 45° and actual 46.0°). The right bank stayed in the rest state. The reason was not traced, so the right bank control is code only.
- The full list of permission conditions, the balance factor and the exact learning conditions of the holding current are only partly traced.

## 8. Pedal, torque and throttle

The pedal does not move the throttle directly. The program turns the pedal into a wanted opening, the opening into a wanted engine torque, and the torque back into a throttle angle. Between these steps it can smooth, raise or limit the torque. `code`

The driver's demand is in two maps of rpm x pedal: **`0xED4E` for AT and `0xEF4E` for MT** (16x16). The result is a wanted opening from 0 to 700. The map `0xE91C` is something else: engine torque by rpm and load ratio. It is used forwards (opening -> torque) and backwards (torque -> opening). `code`

Cruise control can only raise the torque: the larger of driver and cruise wins. The vehicle speed limiter can only lower it. After that come the caps, the idle air, and the stability control request, which can only close the throttle. All steps run every 10 ms; the motor position loop runs every 2 ms. `code`, periods `emulator`

```mermaid
flowchart TD
    P(["pedal sensors<br/>main + sub"]):::sensor --> PC["zero point, 0x10844 curve<br/>pedal 0..700"]:::calc
    PC --> M["driver demand rpm x pedal<br/>0xED4E AT / 0xEF4E MT"]:::table
    M --> LR["opening -> area -> load ratio<br/>0xE8D2, 0xEC8E, 0xEC4E"]:::table
    LR --> TQ["engine torque map<br/>0xE91C"]:::table
    TQ --> SH["rate limit, MT only<br/>0x8ED2..0x92EC"]:::table
    CR(["cruise torque<br/>0x5B5E0"]):::sensor --> MX["larger of the two"]:::calc
    SH --> MX
    MX --> MN["smaller of the two"]:::calc
    SL["speed limiter<br/>208 AT / 224 MT km/h"]:::calc --> MN
    MN --> INV["torque -> load ratio<br/>0xE91C backwards, caps"]:::calc
    INV --> AR["area + idle air area"]:::calc
    ID(["idle air flow<br/>80526C"]):::sensor --> AR
    AR --> AN["area -> angle<br/>0xEC0E"]:::table
    VDC(["stability control<br/>CAN 501, closes only"]):::sensor --> F["final target 8056E8<br/>clamp 20..2800"]:::calc
    AN --> F
    F --> MO(["throttle motor"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

**Order of the calculation**

| step | formula | RAM | table / constant |
|---|---|---|---|
| pedal | `(sensor - learned zero - 524) x 25600 / 27040`, max 25600, curve, `x 448 >> 14` = 0..700 | `805790` -> `8055A8` | `0x10800`, `0x10844` / `0x10854`, `0x1070E` |
| idle flag | on at 0, off from 0.5 % | `805C62` | `0x10806`, `0x10808` |
| wanted opening | map(rpm, pedal) | `8056D8` | `0xED4E` / `0xEF4E` |
| flow area | table(opening x 4) | `8056D6` | `0xE8D2`, axis `0xEC0E` |
| load ratio | table(area / 80 / rpm) | `8056EC` | `0xEC8E` (`0xEBCE`) small, `0xEC4E` (`0xEB8E`) large |
| wanted torque | map(rpm, load ratio) - 32768; the unit fits 0.1 Nm (`guess`), max 1824 at 4800 rpm | `8059A8` | `0xE91C` |
| rate limit | rise and fall per 10 ms, by gear and rpm; 255 = no limit | `8056D0` | `0x9014..0x9293`, crossing torque `0x8ED2..0x9011` |
| + cruise | `max(driver, cruise)` | `8056F6` | cruise result `8058B6` |
| - speed limiter | `min(torque, limiter)` | `805724` | limiter `805726` |
| back to load ratio | `0xE91C` searched backwards | `8056F0` | `0xE91C` |
| cap | `min(ratio, ratio of the cap torque)` | `80570A` | cap byte `805736` x 20 |
| area | load ratio -> area per rpm x rpm | `8056E4` | `0xEC8E` / `0xEC4E` backwards |
| + idle air | always added | `8056DC` | `(80526C / 51 - 48) x 8690 >> 13`, `0xF24E`, `0xE91A` |
| angle | table(area sum); 1/40 degree (`guess`) | `8056E6` | `0xEC0E`, axis `0xE8D2` |
| final target | choice below, then clamp 20..2800 | `8056E8` | `0xECCE`, `0x1074A` |

**What wins at the end** (`0x56F14`, first match): motor power off -> 5.4 degrees (`0xF24F`); pedal fault mode -> limited pedal + idle angle; engine not running -> pedal + 45; stability control request (`804151.10`) -> `805944`; manual car, ignition switched off -> shut-down ramp `805708`; else the normal angle.

- **Rate limit.** All AT values are 255, so the shaping works only in manual cars, from 4 km/h. MT gear 1: rise 16 units per 10 ms below the crossing torque, 20 to 40 above it. `code`
- **Near full load** the pedal value is used directly, not the way through torque. The switch point is about 98.7 % load ratio (`0xEB5E` x `0xEB7E`). `code`
- **Vehicle speed limiter**, `0x55F60`. Limit `0xF1D6` = 208.0 km/h (AT), `0xF1D8` = 224.0 km/h (MT). `limit torque = I / 10 + 37 x (limit - speed)`, speed in 0.1 km/h. `I` starts at 10000 and moves by 10 x error every 100 ms, from 3 km/h below the limit. `code`, `emulator`
- **Gearbox.** The torque limit byte from CAN 421 (`80546E`) is raised to at least 255 before use (`0xF25F`). So in the stock program the gearbox does **not** close the throttle. AT has a cap by pedal, `0xF2C1`, but only while the flag `805CF5` is off and cruise is off. Caps by rpm `0xF2D3` / `0xF2DB` are all 255 = no cap. `code`
- **Stability control (VDC).** The frame CAN 501 (buffer `805406`) gives the torque `805458` in byte 3 and flags `805393` in byte 4. Request active: bit `805393.01` and no fault. Target = map `0x87E6`(torque, rpm) x `0x87C6`(air temperature) x 2, plus a correction from the torque error (`0x8766` and a slow part). It is limited between the idle angle and the driver's angle, so it can only close. Used only when `805CF3` is set, which needs an automatic gearbox and a flag in byte 4 of CAN 512. `code`
- **Cruise**, `0x5B5E0` every 50 ms. Output = control value x gear factor + road-load torque by set speed (`0xE874`). When cruise switches on or off, the change is filtered for up to 1 s. `code`
- **CAN fault cap.** While the CAN / P0600 fault bit `80B21A.01` is set, the cap byte is 74 = 1480 torque units (`0xF25E`). `code`, `emulator`

**Torque models**

| function | job |
|---|---|
| `0x41F08` | Builds the engine frames for the gearbox and VDC (buffers `8053CE`, `8053D6`, `8053DE`). Torque = `0x9326(rpm, load) x 0x94B2(coolant) x 0x94BA(ignition retard, axis 805EAE) >> 14 - A/C part`, sent as `805441`. Second model `0x95C2` -> `80545A` = torque without cuts; `x active cylinders / 8` -> `805459`. |
| `0x21A48` | Only with `805CF3`. Ratio = `VDC torque x 256 / 80545A` -> `805963`. Small ratios (thresholds `0xE783..0xE785` = 0, 1, 2) give 2, 4 or 6 in `805960`: a second way for VDC to cut cylinders. 8 = no cut. |
| `0x298E0` | VDC torque -> throttle angle (`0x87E6` x `0x87C6`), see above. |

Code: `0x5159C`, `0x50764`, `0x508C8`, `0x53EE0`, `0x54210`, `0x5581C`, `0x55F60`, `0x56078`, `0x56650`, `0x56CD0`, `0x56D94`, `0x56F14`, `0x56B58`, `0x296A4`, `0x29748`, `0x297C4`, `0x298E0`, `0x5B5E0`, `0x5C200`, `0x5212C`.

**Simplified or unknown:** the terms of the motor position loop (`0x52630`, `0x531F0`) were not traced. Units "0.1 Nm" and "1/40 degree" are guesses from the size of the numbers. The meaning of `805CF5` (a shift flag from CAN 420) is a guess. The stability control path was not run in the emulator.

## 9. The second throttle calculation

The program calculates the pedal-to-throttle chain twice. The second calculation has its own code, its own RAM (`805DE0..805E67`) and **its own copy of the tables at 0x7F1xx..0x7FExx**. After each stage the two results are compared. If they differ by more than a tolerance in 20 checks in a row (`0x109AC`; 200 ms), a fault bit is set. `code`

A fault bit sets `805CA8` and `805C6F`. The rule for motor power (`0x53C14`) then gives `805C71` = 0, and the throttle goes to its spring position target of 5.4 degrees. The stored code is **P0607**. `code`; bits and code `emulator`

The second path takes the **main** result of the stage before as its input. So an error does not add up: one wrong table trips only its own stage. `emulator`

```mermaid
flowchart TD
    S(["pedal sensors, rpm"]):::sensor --> A["main path<br/>tables 0x8ED2..0xF2B8"]:::table
    S --> B["check path<br/>copies 0x7F116..0x7FEC4"]:::table
    A --> C{"7 comparisons<br/>0x6A6D0..0x6A994"}:::calc
    B --> C
    C -->|"inside tolerance"| D["counter = 0"]:::calc
    C -->|"outside"| E["counter + 1"]:::calc
    E -->|"20 in a row"| F["fault bit<br/>80B279 / 80B27A"]:::calc
    F --> G["805CA8, 805C6F = 1"]:::calc
    G --> H(["motor power off<br/>P0607"]):::out
    A --> T(["throttle target"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

| comparison | function | main | check | tolerance | fault bit |
|---|---|---|---|---|---|
| pedal sensors | `0x6A920` | `8055A8` | `8055AA` | 23 (`0x109A0`) | `80B279.02` |
| pedal | `0x6A6D0` | `8055B8` | `805DE2` | 23 | `80B279.01` |
| load ratio | `0x6A744` | `8056EC` | `805DF6` | 2622 = 4 % (`0x109A2`) | `80B27A.80` |
| shaped torque | `0x6A994` | `8056D0` | `805DF8` | 100 (`0x109A8`) | `80B27A.08` |
| torque with cruise | `0x6A7B8` | `8056F6` | `805DFA` | 100 (`0x109A6`) | `80B27A.40` |
| area | `0x6A82C` | `8056E4` | `805E2A` | 56 (`0x109A4`) | `80B27A.20` |
| final angle | `0x6A8A0` | `8056E8` / 4 | `805E24` / 4 | 23 (`0x109A0`) | `80B27A.10` |

The torque and angle checks run only with motor power on, ignition on and at least 400 rpm (`0x109AA`). `code`

**For anyone who edits a throttle map: change both places.** All pairs below are byte-for-byte equal in the stock ROM (checked by script).

| what | main | copy |
|---|---|---|
| driver demand AT | `0xED4E` (axes `0xF14E`, `0xF18E`) | `0x7F590` (`0x7F990`, `0x7F9D0`) |
| driver demand MT | `0xEF4E` (axes `0xF16E`, `0xF1AE`) | `0x7F790` (`0x7F9B0`, `0x7F9F0`) |
| pedal pre-curve AT / MT | `0xED0E` / `0xED2E` (axis `0xECEE`) | `0x7F54E` / `0x7F56E` (`0x7F52E`) |
| pedal sensor curves | `0x10844` / `0x10854` | `0x7F136` / `0x7F146` |
| engine torque | `0xE91C` (axes `0xEB1C`, `0xEB3C`) | `0x7F1A4` (`0x7F3A4`, `0x7F3C4`) |
| area of opening | `0xE8D2` / `0xEC0E` | `0x7F164` / `0x7F464` |
| area per rpm <-> load ratio | `0xEBCE` / `0xEC8E` and `0xEB8E` / `0xEC4E` | `0x7F3E4` / `0x7F4A4` and `0x7F424` / `0x7F4E4` |
| crossing torque | `0x8ED2..0x9011` | `0x7FA92..0x7FBD1` |
| rise and fall limits | `0x9014..0x9293` | `0x7FBD4..0x7FE53` |
| their rpm axis; pedal factors | `0x9294`; `0x92A4..0x92F3` | `0x7FE54`; `0x7FE64..0x7FEB3` |
| pedal speed factors | `0xF260..0xF2AF`, `0xF2B8` | `0x7FA15..0x7FA64`, `0x7FA6D` |
| constants | `0xE916`, `0xE918`, `0xECCE`, `0x1074A` | `0x7F524`, `0x7F526`, `0x7F528`, `0x7F52A` |
| constants | `0xF24E`, `0xF24F`, `0xF250`, `0xF251`, `0xF252` | `0x7FA13`, `0x7FA11`, `0x7FA12`, `0x7FA10`, `0x7FA14` |
| constants | `0xE91A`, `0xECCC`, `0xF2E3..0xF2E8` | `0x7F58E`, `0x7F4E2`, `0x7FA77..0x7FA7C` |

**No copy** (both paths use the same result): speed limiter `0xF1CE..0xF1DC`, switch point `0xEB5E` / `0xEB7E`, caps `0xF25E`, `0xF2C1`, `0xF2D3`, `0xF2DB`, all cruise tables, all idle tables, the VDC tables. `code`

Code: `0x51BA8`, `0x5092C`, `0x50AB4`, `0x54074`, `0x54E54`, `0x55BC0`, `0x567F8`, `0x56D34`, `0x56E58`, `0x57098`, `0x6A6D0`..`0x6A994`, `0x6AA68`, `0x6AA8C`, `0x536F8`, `0x53AB8`, `0x53C14`.

**Simplified or unknown:** a small change of one copy can stay hidden. With `0xEF4E` x 0.8 alone, no fault came at 2000 rpm and half pedal, because the load ratio moved by less than 4 %. At another point the same file could trip. The emulator held motor power on, so the last step (power off) is from code only. Whether the fault clears within the same drive was not traced.

## 10. Idle

The idle program makes one number: the wanted air flow `80526C`. It is a sum of many small parts, corrected for coolant and air temperature. This flow becomes a throttle area and is **always added** to the pedal area, not only at idle. `code`

The target speed comes from coolant tables. Several conditions can only raise it. A controller compares target and real speed every 40 ms and adds or removes air. Slow learning moves the lasting part of the correction into stored values. Ignition helps at the same time because it reacts faster than air. `code`

```mermaid
flowchart TD
    CT(["coolant"]):::sensor --> TS["target speed tables<br/>0xF7B4.. AT, 0xF854.. MT"]:::table
    AC(["A/C, power steering,<br/>gear, low battery"]):::sensor --> TG["highest demand wins<br/>805341"]:::calc
    TS --> TG
    TG --> CO["controller, 40 ms<br/>805292"]:::calc
    N(["rpm, manifold pressure"]):::sensor --> CO
    CT --> BF["base flow 0xF764.. / 0xF804..<br/>+ start, loads, driving"]:::table
    CO --> SUM["flow sum x coolant x air<br/>0x490E4, 80526C"]:::calc
    BF --> SUM
    CO --> LE["learning<br/>80B547.., 80B374"]:::calc
    LE --> SUM
    SUM --> TH(["throttle area<br/>added to the pedal"]):::out
    TG --> IG["speed error -> timing<br/>0xB646 / 0xB656"]:::table
    IG --> SP(["ignition"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

**Target speed** (`0x44CB4` and `0x44FF8`). The stored number is `(x + 72) x 6.25 rpm`. The tables sit in the blocks `0xF744` (AT) and `0xF7E4` (MT), at +`0x70`, +`0x80`, +`0x90`, chosen by the state `80534A`. State 1: just started, start coolant below 0 °C. State 2: just started, warmer. State 3: MT, or AT in neutral. State 4: AT in gear for a while. States 1 and 2 end when the driver leaves idle, or when an AT is put in gear. `code`

Warm base value: 650 rpm. The other demands are lower limits; the highest one wins:

| demand | stock value | constant |
|---|---|---|
| just after start, until 1000 rpm was reached, then falls | 1050 rpm | `0xE0E6` |
| A/C on, MT or AT neutral: normal / high pressure | 775 / 850 rpm | `0xE11A`, `0xE11C` / `0xE11B`, `0xE11D` |
| A/C on, AT in gear: normal / high pressure | 625 / 700 rpm | `0xE118` / `0xE119` |
| power steering switch, and some time after | 700 rpm | `0xE0E4`, `0xE0E5` |
| battery voltage low for a long time | 850 rpm | `0xE0EF..0xE0F1` |
| MT, in gear, moving (about 4 km/h) | 575 rpm | `0xE0B5` |
| AT: demand from the gearbox (`805483`) | limited to 1000 rpm | `0xE25F` |

A stored service offset (`80B545`, `80B546`) is added first: 4 steps = 25 rpm per count, allowed range -100..+300 rpm (`0xE0DB..0xE0DE`). `code`

**Air flow** = `((sum + controller) x coolant factor / 128) x air factor / 128`, between a minimum and 219. One unit = 256 counts in RAM.

| term | sign | RAM | table |
|---|---|---|---|
| base by coolant and state | + | `80533F` | `0xF764..0xF784` AT, `0xF804..0xF824` MT; `0xE308` |
| extra air after start, falls to 0 once the target was reached | + | `80526E` | `0xE13E` AT, `0xE14E` MT |
| driving (from 6 km/h), by rpm x coolant | + | `80533B` | `0xF794` x `0xF7A4` AT, `0xF834` x `0xF844` MT |
| loads: A/C, gear, electric loads, fans | + | `805266` | `0xDFCC..0xE04C`, 0xDE7A.., `0xE0C2..0xE0CF` |
| anti-stall and A/C switch-on | + | `805264` | `0x46C2C` |
| EGR | + | `805333` | `0xE191` |
| ignition later than normal | + | `805280` | `0xE170` x `0xE181` |
| change from drive to idle | + | `8052B0`, `805306` | `0xDDD8`, 0xDF58.. |
| slow trim | +/- | `80534C` | stored in `80B547..80B549` |
| long-term learned value | +/- | `80B374` | limits 0..8602 (`0xDE00`, `0xDDFE`) |
| secondary air pump on | + | `805318` | `0xDFA8`, `0xDFB8` |
| controller | +/- | `805292` | below |
| coolant factor, air factor | x | `805382`, `805383` | `0xE328`, `0xE330` (all 128 = 1.0) |
| minimum / maximum | limit | `805331`, `805330` | `0xF744` / `0xF754` AT, `0xF7E4` / `0xF7F4` MT |

While cranking, a separate flow by coolant is used: `0xE11E` (AT), `0xE12E` (MT). `code`

**Controller** (`0x480BC`, `0x484A0`, `0x48390`, `0x485B8`). It works on manifold pressure, not only on speed:

1. Wanted pressure `805278` = `base pressure 80527C + 805340 x (speed error - 80528E)`. The gain `805340` is `0xE1F9` AT / `0xE1FF` MT by rpm. `80528E` damps fast speed changes (`0xE20B`).
2. Main part `805244` = `(wanted pressure x target speed - real pressure x real speed) >> 7`, x `0xE0B1`.
3. Fast part `805248` = pressure change x `0xE0B2` / 2 x `0xDCFE`.
4. Sum `805294` = learned part `805296` + `805244` / 256 + `805248` / 256. After limits it is `805292`. The upper limit seen is +33 units (`0xD966`).

The switch `0xE0F2` = 1 makes the program skip the results of four 9x9 maps (`0xDA40`, `0xDAE2`, `0xDB84`, `0xDC26`). They are calculated but have no effect in the stock program. `code`

**Learning**

- Fast (`0x48970`): `805296` follows the controller output, with factor 255/256 per run (`0xE23B`). `code`
- Slow trim (`0x48AF4`): car standing, speed error below 50 rpm, 3 s stable. If the controller holds more than +1.2 units, the trim goes up by 1; below -3 units it goes down by 1. Separate values with and without A/C. `code`
- Long-term (`0x48E14`): from 60 s after start, coolant from 80 °C, controller quiet. The average is used when the ignition is switched off, after more than 100 samples. Then `80B374` moves by +215 or -123 (0.84 or 0.48 units). `code`

**Ignition help** (`0x4C594`). Speed too low: up to +9 counts (`0xB646`). Speed too high: down to -6 counts (`0xB656`). One count is about 0.35 degree (from the formula in `0x4A01C`), so about +3.2 and -2.1 degrees. It acts only at idle. The strength factor `805ED8` is 255/256 in every case in stock. `code`; -6 at 400 rpm too fast: `emulator`

Code: `0x44794`, `0x44984`, `0x44A7C`, `0x44CB4`, `0x44FF8`, `0x459C8`, `0x45FBC`, `0x46C2C`, `0x47104`, `0x47988`, `0x47B8C`, `0x480BC`, `0x48390`, `0x484A0`, `0x485B8`, `0x48610`, `0x48970`, `0x48AF4`, `0x48E14`, `0x490E4`, `0x49180`, `0x4C42C`, `0x4C594`, `0x56CD0`.

**Simplified or unknown:** the load part `0x45FBC` and the limits in `0x48610` have many more cases than shown. The unit of the air flow is not known. The anti-stall part `0x46C2C` was read only roughly. The way from `805ED0` to the final ignition angle (`0x4CC3C`) was not followed step by step.

## 11. EGR, fans, alternator and limiters

### EGR target

The valve is a stepper motor. Target steps = map(rpm, load) x correction `8050C8` / 128, then through the curve `0xAD68`, at most 52 steps (`0xAD57`). There is one map for AT (`0xAA57`) and one for MT (`0xABD7`). If any condition fails, the target is 0. `code`

| condition | on | off again |
|---|---|---|
| coolant | from 75 °C | below 70 °C |
| speed | from 20 km/h | below 16 km/h |
| speed, upper | below 120 km/h | from 122 km/h |
| rpm | 1200 to 3500 rpm | below 1100, from 3600 rpm |
| load | about 0.18 to 0.69 g/rev | below 0.12, from 0.76 g/rev |
| intake air | 5 to 50 °C | below 0, from 55 °C |
| throttle | below `0xAA23` (AT) / `0xAA33` (MT) by rpm | |
| time since start | 25.4 s (`0xAA1A` = 254 x 0.1 s) | |
| other | not idle, no quick throttle opening, no related fault, fitted (option `0x8030` bit `0x10`) | |

Code: `0x29F60`, `0x2A698`, `0x2B2D0`, stepper `0x29C2C` (1 ms), equipment and tables `0xA9D8`..`0xAA1F`.

### Radiator fans

Two relay outputs: port 80070E bit `0x20` (fan 1) and bit `0x10` (fan 2). Four stages: 1 = off, 2 = fan 2, 3 = fan 1, 4 = both. The stage comes from the table `0x8E6C` by coolant band, speed band, A/C and A/C pressure. `code`

| coolant | standing, A/C off | standing, A/C on (normal / high pressure) | from 106 km/h, A/C off |
|---|---|---|---|
| below 96 °C | off | fan 1 / both | off |
| from 96 °C (off below 92 °C) | fan 1 | fan 1 / both | off |
| from 100 °C (off below 94 °C) | both | both | both |

Speed bands start at 20, 70 and 106 km/h (`0x8EB1..0x8EB3`, unit 2 km/h). With a coolant sensor fault both fans run. With ignition off both are off. `code`

Code: `0x2900C`, `0x290FC`, `0x291C8`, `0x294A8`. Diagnosis: `0x34414`, `0x345AC`.

### Alternator

`0x4E130` picks one of two alternator levels: 0 (normal) or `0x400` (lower charging, to unload the engine). The change is a ramp: up 1024 at once, down 10 per run. The lower level is allowed only when no big load is on: no blower, lights, defogger, fans, wipers or secondary air pump, the value `8042AE` (battery voltage, `guess`) not below the table `0xE80A` for long, and 60 s or 17.5 s after start (`0xE7E0`, `0xE7E2`, by start coolant). Which level means "lower charging" is a `guess` from these conditions.

### Rev limiter: fuel cut, in two steps

The rev limiter does not touch the throttle. It compares the time for part of a crank turn (`804CBC`) with constants: `rpm = 120 000 000 / period`. `code`, `emulator`

| gearbox | half of the cylinders off | all cylinders off |
|---|---|---|
| MT | from 7300 rpm (`0xD2E4` = 16438) | from 7400 rpm (`0xD2E6` = 16216) |
| AT | from 7000 rpm (`0xD2E8` = 17142) | from 7100 rpm (`0xD2EA` = 16901) |

There is no hysteresis in this function. The number of firing cylinders is `804434` / 2 (8 = all, 4 = two, 0 = none).

### Speed limiter: throttle first, fuel cut behind it

| gearbox | throttle limiter (`0x55F60`) | two cylinders off | all off |
|---|---|---|---|
| MT | 224 km/h | 228 km/h (`0xD30A` = 113) | 230 km/h |
| AT | 208 km/h | 212 km/h (`0xD309` = 105) | 214 km/h |

The fuel cut by speed works only from 1000 rpm (`0xD32C`). `code`, values `emulator`

```mermaid
flowchart TD
    R(["crank period 804CBC"]):::sensor --> RL["rev limit periods<br/>0xD2E4..0xD2EA"]:::table
    V(["vehicle speed"]):::sensor --> VF["fuel cut speed<br/>0xD309 / 0xD30A"]:::table
    V --> VT["throttle speed limit<br/>0xF1D6 / 0xF1D8"]:::table
    X(["overrun, faults,<br/>high rpm standing"]):::sensor --> CY
    RL --> CY["firing cylinders<br/>0x21810, 804434"]:::calc
    VF --> CY
    CY --> INJ(["injectors"]):::out
    VT --> TQ["torque limit 805726"]:::calc
    TQ --> TH(["throttle"]):::out
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

### Other fuel cuts in the same function

- **Car standing with high rpm**, `0x21094`: off idle, coolant from 60 °C, for 30 s from 5600 rpm, 70 s from 4000 rpm, 300 s from 2600 rpm or 1200 s from 2000 rpm. Then all fuel is cut from 1500 rpm until below 1250 rpm. `code`
- **Certain faults** (`80B210.01` or `80B214.80`): all fuel cut from 4400 rpm (`0xD308`). `code`

Code: `0x21638`, `0x2137C`, `0x21810` (chooses the number of cylinders), `0x1E5F0` (sets the injection time of cut cylinders to the dead time only), `0x21094`, `0x2130C`, `0x20F48`.

**Simplified or unknown:** the overrun fuel cut (`0x20274`) is described in [section 4](#overrun-cut). The exact meaning of the throttle band in the fan table (`0x8EAB` = 91, `0x8EAC` = 68) was not proven.

## 12. Diagnostics and logging

### How a fault becomes a code

```mermaid
flowchart TD
    S(["sensor value or<br/>self-test"]):::sensor --> T["test function with its own<br/>limits and time"]:::calc
    T -- "bad for long enough" --> N["fault now<br/>80B1AC and up"]:::calc
    N --> M["fault in this drive cycle<br/>8041A8 and up"]:::calc
    M --> E["saved codes, freeze frame<br/>EEPROM queue 0x2E558"]:::calc --> TOOL(["scan tool"]):::out
    N --> FS["substitute values<br/>fail-safe states"]:::calc
    M --> MIL["lamp decision<br/>0x31420"]:::calc --> L(["warning lamp<br/>P7, 0x31B30"]):::out
    OK["3 cycles without the fault<br/>0x31738"]:::calc --> MIL
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
    classDef out fill:#dcfce7,stroke:#15803d,color:#111827
```

- Faults are single bits in 16 words of 32 bits. [dtc.csv](../definitions/dtc.csv) lists 161 codes with their bits and the functions that set them.
- `0x30FBC` works out 48 general conditions through the table `0x7BF24`. The tests use them to decide whether they may run.
- The counter `80B4F5` controls the lamp: 0 when a fault is present, 3 when the lamp may go off.
- Many tests change what the engine does at the same moment. An airflow sensor fault switches to the table `0x0B91E`, a knock sensor fault sets IAM to 0, and a throttle fault switches the motor off.

### Logging

```mermaid
flowchart LR
    T(["logger or scan tool"]):::sensor -- "CAN ID 7E0<br/>or K-line" --> R["request decoder<br/>0x78FE4"]:::calc
    R --> O["OBD services"]:::calc
    R --> S["SSM request A8<br/>list of numbers"]:::calc
    S --> TB["pointer table 0x7C434<br/>numbers 0x000 to 0x34F"]:::table --> V["scaled copies in RAM<br/>made by 0x3F468"]:::calc
    O --> V
    V -- "CAN ID 7E8" --> T
    classDef sensor fill:#dbeafe,stroke:#1d4ed8,color:#111827
    classDef table fill:#fef3c7,stroke:#b45309,color:#111827
    classDef calc fill:#f3f4f6,stroke:#4b5563,color:#111827
```

- SSM requests take **numbers from 0x000 to 0x34F**, not RAM addresses. A logger definition that reads raw RAM does not work with this ECU.
- [ssm_parameters.csv](../definitions/ssm_parameters.csv) lists the parameters and the RAM byte behind each one.
- Over CAN the ECU refuses a request for several values (`7F A8 12`) unless the first value is 0: `0x785FC` writes the first answer over the mode byte and checks that byte again. The [logger](logger.md) asks for a byte that is always 0 first. Over the K-line there is no such problem. `code`, `emulator`
- OBD PID 44 (lambda target) is exactly 1.0 whenever the closed loop is active, also with a rich target. `code`, `emulator`
- Identification, reading fault codes and clearing them work over CAN on two recovered ECUs on the bench (`hardware`).

## What to watch when you tune

This list follows from the sections above. It is not a tuning guide.

| You change | Also think of |
|---|---|
| any throttle, pedal or torque table | its second copy at `0x7F1xx-0x7FExx`, see the list in [section 9](#9-the-second-throttle-calculation) |
| base timing | all four maps `0x0AEA0`, `0x0B020`, `0x0B1A0`, `0x0B320` |
| knock advance | it comes on top of the base timing, up to 17° in stock, and it is scaled by IAM |
| open loop mixture | three maps: `0x0C549`, `0x0C3C9` with low IAM, `0x0C249` when the cams are not allowed. The code uses `2 - lambda`, not `1 / lambda` |
| rev limit | two period values per gearbox, `0x0D2E4-0x0D2EA`. They are times: a smaller number means more rpm |
| speed limit | the throttle limit and the fuel cut behind it |
| anything | run `tools/fix_checksums.py`, then `emulator/verify_rom.py`. The emulator finds crashes. It does not know what an engine can stand |

## What is simplified or unknown

Most sections end with their own list. In general:

- The emulator runs the code, not an engine. It shows what the program calculates from given inputs. It says nothing about power or knock.
- The emulator has no throttle motor, no injector or valve current and no knock signal. Tests in these areas hold a few RAM values fixed. [software-checks.md](software-checks.md) names them.
- The unit "0.1 Nm" for torque and "1/40 degree" for the throttle angle fit the numbers but are not proven.
- The stability control request, the EGR conditions, the fans and the alternator are read from the code only.
- The motor position loop of the throttle, the gains of the lambda controller and the pressure correction formula were not traced.
- Of the 741 tables, 64 have no known meaning. They are marked in [maps.csv](../definitions/maps.csv).
