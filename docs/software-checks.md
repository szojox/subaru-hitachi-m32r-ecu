# Emulator checks of the software description

These runs back the statements marked `emulator` in [software.md](software.md). Every run used the stock program or a temporary copy of it. A RAM value that is held fixed shows what the code does with it. It does not show that a real car reaches that state.

How to run the emulator: [emulator.md](emulator.md).

## Airflow and fuel

Common input: `--engine 3000:300:600 --adc 1.5=500 --adc 1.2=700 --adc 0.0=300 --adc 0.1=500 --hold 0x805DCF=0 --hold 0x805C82=0 --hold 0x805C83=0`.
The first hold allows injection. The other two select the state "AVCS allowed", which the emulator does not reach by itself in these runs.

| Check | Input change | Result |
|---|---|---|
| MAF curve | `--adc 1.5=` 200, 350, 500, 650 | `805B60` = 691, 2990, 8548, 18911; the table gives 691, 2990, 8548, 18912. **Pass** |
| load formula | same runs | 47, 211, 602, 1334; calculated 48, 212, 603, 1335. **Pass** (rounding) |
| pulse formula | common input | `804D20` = 543, dead time 165, pulse 1251 = 2 x 543 + 165. **Pass** |
| maps are added | `0x0BBBC` + 16, then `0x0BEE8` + 16, then both, in all cells | `804D20` = 545 -> 623, 623, 701. That is +78, +78, +156. Multiplying would give 712. **Pass** |
| dead time line | `--adc 1.2=` 500, 600, 700, 750 | 266, 215, 165, 141, equal to the formula. **Pass** |
| pressure correction | `--adc 1.0=` 300, 500, 800 | `805B8C` = 31316, 32413, 33994. It falls when atmospheric pressure (`--adc 0.9`) rises. **Pass** (direction only) |
| MAF fault | `--adc 1.5=0` | P0102; `805B60` = 325 but `805B62` = 18944 = 74 x 256, load 1336. **Pass** |
| MAP fault | `--adc 1.0=0` | P0107; `8043E6` = 24192 (100.8 kPa) from the table, `805B8C` = 32768, load unchanged at 602. **Pass** |
| map choice | 4500 rpm, `--adc 1.0=800`, throttle and pedal signals open; hold `80B4F3` = 8, then 7, then `805C83` = 1 | `804896` = 110, 102, 111. Factor `8054DA` = 145, 153, 144. **Pass** |
| closed loop | hold `804121` = `0x14` and `80510C` = 0, `--adc 1.3=` 425, 430, 440 | `805CE6` = 1; correction 33680, 35963, 45056 (upper limit). Pulse 1271, 1343, 1635. **Pass** |
| rich mode in closed loop | same holds, 3000 rpm, throttle open, `--adc 1.3=420` | `805D0F` = 1, target `804A98` = 24576 (0.875), correction 45056, so the controller works to the rich target. **Pass** |
| same at 4500 and 6400 rpm | same | `805CEC` = 1 and the correction stays 1.0. The state that causes this was not identified. **Open** |
| overrun cut | hold idle flag `805C62` = 1, `80534A` = 5, `804460` = 8, `80443C` = 200 | 3000 rpm: `805C92` = 1, cylinder counters set, `804D2C` still 1251. **Pass** |
| overrun, no cut | same with `80443C` = 50, or with 1500 rpm (limit 1650) | `805C92` = 0 in both. **Pass** |
| cranking | 200 rpm, `--adc 1.5=200`, 2.5 to 9 s | `80438E` = 0 and `80438A` = 0 already at 2.5 s, `80438C` = 1025 stays. The fade itself was **not** seen |

Not tested: resume after overrun, flood clear, overheat enrichment, warm-up and after-start fading, wall film terms, learning, secondary air target.

## Ignition, knock and cams

Stock ROM, one run at a time. Base command:

`emu run <stock ROM> --ms 4000 --engine RPM:300:600 --anomalies 0 --can-every 10:512:... --can-every 10:513:... --can-every 10:501:... --adc ... --hold ADDR=VALUE:SIZE --ram-out r.bin`

The terms were read from the RAM dump and added up outside the emulator, then compared with `805EA4` from the ROM.

| Run | Terms in counts | Sum | ROM `805EA4` |
|---|---|---|---|
| 3000 rpm, warm | 182 | 182 | 182 (35.9°), SSM shows 36° |
| 3000 rpm, coolant 32 °C | 186 + 9 coolant | 195 | 195 (40.4°) |
| 3000 rpm, intake air 90 °C | 158 - 5 air + 11 advance | 164 | 164 |
| 2000 rpm, load 1.47, IAM held 16 | 130 - 3 + 31 | 158 | 158 (27.4°) |
| the same, `8042E0` held 512 (2°) | 130 - 3 + 31 - 5 | 153 | 153 |
| the same, `80B54A` held 3, IAM 8 | 130 - 3 - 8 + 14 | 133 | 133 |
| 3000 rpm, `8054EC` held 28 | 182 - 3 - 28 | 151 | 151 |
| 3000 rpm, `805D2E` held 1 (EGR open) | 175 - 3 + 2 | 174 | 174 |
| 2000 rpm, load 1.47, AVCS allowed | 108 - 3 + 17 (base 108 instead of 130) | 122 | 122 |
| 2000 rpm, `805D03` held 1, `8042E0` held 512 | 130 - 3 - 5 + 14 | 136 | 136 |
| 3000 rpm, `805C80` held 1 (throttle in fail-safe) | 179 - 56 | 123 | 123 |
| 2500 rpm, constant knock, warm, 7 s | fine cell -41 (-10.25°), IAM 0, feedback 4° | 101 | 101 |
| 2500 rpm, knock sensor fault held | feedback 8°, IAM 0 | 119 | 119 |
| 800 rpm, idle sum | 122 - 1 + 0 - 56 fail-safe | 65 | 65 (-5.3°) |

| Other check | Input | Result |
|---|---|---|
| recovery period | `8042D1` at 4.0, 4.1, 4.2 s | 99, 109, 119: one count per 10 ms, so 150 counts = 1.5 s |
| IAM learning without knock | 2500 rpm, load 1.18, 4 s and 7 s | IAM 12, then 16 and learning finished |
| IAM and mixture | 5200 rpm, `805C82`, `805C83` held 0 | `804896` = 102 with IAM 7, 110 with IAM 8 |
| AVCS target, warm | 2000 rpm, load 1.47, coolant 83 °C, `804280` held 300, `805C64` held 0, cam signal moved | target 45° on both banks |
| AVCS blend | the same at 55 °C and 44 °C | 33° and 25°; formula gives 33.75 and 25.5 |
| AVCS in neutral | `805C64` = 1 | target 0° |

## Throttle, idle and limits

Base command: `emu run ROM --anomalies 0 --ms 2600 --engine RPM:300:600 --adc ...` with ADC 0.0 = 250 (79 °C), 1.2 = 700, pedal on 1.6 and 1.8, CAN 512 / 513 / 501 every 10 ms. The motor hardware is missing in the emulator, so `--hold 0x805c71=1` (motor power) was needed for all throttle tests, and `--hold 0x80b21a=0` to remove the CAN fault cap. Fuel cut tests also need `--hold 0x805dcf=0`, because another enable flag is not met in the emulator.

| check | input | result |
|---|---|---|
| task periods | `--watch` | `0x71C8`, `0x7254`, `0x7198`: 200 hits in 2 s; `0x5212C`: 999; `0x29C2C`: 1999 |
| pedal chain | 2000 rpm, pedal ADC 150..700 | pedal 0 at 150 / 200, 262 at 400, 700 at 700 |
| both paths agree | 5 points, stock ROM | all 7 counters 0; e.g. area 7848 = 7848, angle 1255 = 1255 |
| **only `0xEF4E` x 0.5** | temporary ROM copy, 2000 rpm, pedal 262 | load ratio 55471 against 64181, counter 219, bit `80B27A.80`, `805CA8` = `805C6F` = 1, bit of P0607 set |
| `0xEF4E` **and** `0x7F790` x 0.5 | same | no fault bit, `805CA8` = 0 |
| only `0xEF4E` x 0.8 | same | no path fault (difference 1237 < 2622) |
| only `0xE91C` x 1.2 | same | torque 1793 against 1494, bits `80B27A.08` and .20 |
| only `0xE8D2` x 0.9 | same | bit `80B27A.10` (final angle) |
| CAN fault cap | without the `80B21A` hold | cap byte 74, full pedal torque limited to 1480 |
| throttle speed limiter, MT | 5000 rpm, full pedal | 200 km/h: no effect; 230 km/h: limiter -2183, only idle air left |
| fuel cut by speed | same | MT 229 km/h: `804434` = 4; 231: 0. AT flags: 213 km/h step 1, 215 step 2 |
| rev limiter MT | full pedal, steady rpm | 7250: 8; 7350: 4; 7500 and 7600: 0 |
| rev limiter AT | `--port 6=4` | 6950: 8; 7050: 4; 7150: 0 |
| idle sum, 700 rpm warm | pedal 0 | base 21 + start 29 + loads 12 + controller 33 = 95; x 197 / 128 = 146.2 = `80526A` |
| target after start | 700 rpm / 1100 rpm | 1050 rpm while 1000 rpm was never reached; else 700 rpm |
| target cold | coolant 32 °C / -2 °C | 1500 / 1800 rpm |
| ignition help | 1100 rpm, target 700 | `805ED0` = 122 (-6 counts) |
| `804280` unit | 1100 rpm, 2.5 / 4.0 / 6.0 s runs | 19 / 34 / 54, so 10 counts per second |

In the emulator P0607 is also stored with the stock ROM, because the motor hardware is missing. The proof for the path check is therefore the fault bit `80B27A.80` and `805CA8`, with the hardware fault bits held at 0.
