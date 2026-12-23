# CAN logger

A small Windows program that records 27 values from the ECU to a CSV file while you drive. It only reads. It changes nothing in the ECU.
It is the logger from [subaru-outback-3.0r-d2uh003r](https://github.com/szojox/subaru-outback-3.0r-d2uh003r), adapted to ROM 4B44307106 (D1624EC3T).

**State: tested with the emulated ECU only.** It has not been connected to a real ECU of this type or used in a car yet.

## You need

- Windows. Nothing has to be installed except the driver of your interface.
- A J2534 interface with CAN (ISO 15765). The program lists all J2534 drivers on the computer and lets you choose.

## Build and run

```
powershell -ExecutionPolicy Bypass -File logger/build.ps1
logger/Logger.exe
```

The script uses the C# compiler that comes with Windows. It makes a 32-bit program because J2534 drivers are 32-bit.

1. Plug in the interface and switch the ignition on.
2. Start `Logger.exe`. With several interfaces it asks once and remembers the answer. **C** changes the choice.
3. Drive. To stop, switch the ignition off or close the window.

Every ignition cycle makes a new file in `logger/logs/`. The files use commas and decimal points, UTF-8. `sessions.txt` lists the files with the ROM ID and
the fault codes. Do not run the logger while you flash a ROM.

## What it records

| Column | Source | Note |
|---|---|---|
| engine speed, vehicle speed, pedal, throttle | SSM `00E`, `010`, `029`, `015` | |
| air flow, air flow meter voltage | `013`, `01D` | air flow is the air that goes into the cylinders, after the manifold model |
| manifold and atmospheric pressure | `00D`, `023` | |
| lambda | `046` and OBD PID 24 | the OBD value has a finer resolution |
| open loop lambda target | OBD PID 44 | see below |
| fuel correction, fuel learning, injection time | `009`, `00A`, `020` | |
| ignition timing | `011` | whole degrees, the value that the coils use |
| IAM | `0F9` | 1 = full advance, 0.5 after a reset |
| timing advance with learning | `028` | knock advance x IAM plus fine learning |
| learned knock correction | `199` | fine learning, see below |
| cam angle and valve duty, right and left | `03C` to `03F` | |
| EGR valve, coolant, intake air, battery, rear O2 | `039`, `008`, `012`, `01C`, `018` | |
| load, notes | | load in g/rev from air flow and engine speed |

The program beeps and writes a note when

- the mixture is leaner than lambda 0.95 after 2 seconds of full throttle (`LEAN`),
- IAM falls (`IAM DROPPED`): the ECU has heard knock and takes ignition timing back.

`sound=0` in `logger/logger.ini` turns the sound off.

The ECU sends its answers in steps of 10 ms. That alone limits the logger to about 10 rows per second, and the interface makes it slower.

## Three things that are special in this ECU

- **A request for several SSM values over CAN is refused unless the first value is 0.** The program at `0x785FC` writes the first answer byte over the
  mode byte of the request, and then checks the mode byte again for the next value. The answer is `7F A8 12`. The logger asks for a fault byte
  without any fault code behind it first (`0x123`, with six others in reserve). It reads 0, and then the ECU answers all the rest. Over the K-line the same request works
  without this trick. Other loggers that read several SSM values over CAN will probably fail here.
- **The learned knock correction has 0.5 degree per count.** Scan tools use 0.25 and show half of the real value. The code is at `0x28000`.
- **The lambda target of PID 44 is always exactly 1.0 while the lambda control is active**, also when the ECU really aims at a rich mixture (`0x3F468`).
  Only in open loop is it the real target.

If the ECU refuses SSM completely, the logger records a shorter list over OBD, without the pedal and the knock values.

## Options

| Option | Meaning |
|---|---|
| `--list` | print the installed J2534 drivers |
| `--dll <file>` | use this driver file |
| `--seconds <n>` | stop after n seconds |

## Test without a car

`logger/test/` holds a fake J2534 interface. It passes the requests to the emulated ECU, which runs the real program in real time. Build the logger first, then:

```
powershell -ExecutionPolicy Bypass -File logger/test/build.ps1
python -X utf8 logger/test/test.py values
```

| Test | Result with the stock ROM |
|---|---|
| `values` | all 27 columns agree with the variables inside the running program, read at the same moment. Conversions come from [software.md](software.md), not from the logger |
| `zero` | a fault bit appears in the byte that is asked first: the logger changes to the next one, with one refused request and no lost row |
| `obd` | the ECU refuses SSM: the 11 OBD columns are right |
| `dropout` | the ECU disappears and comes back: the logger opens a new file |
| `choice` | list of interfaces, wrong input, remembered choice. Adds two test entries to the registry of the current user and removes them |

The emulated engine stays at one point in this test: 3000 rpm, warm, closed loop. The cam angle of the right bank and the open loop lambda target were seen only at their rest value.
