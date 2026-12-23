# Emulator

It runs the original ROM: CPU core, interrupts, timers, ADC, serial ports, CAN, watchdog, EEPROM, crank and cam signals.
Needs gcc and Python 3. On Windows it uses WSL. Put your ROM at `rom/stock.bin` first.

```
python emulator/verify_rom.py modified.bin
```

Exit code 2 means do not flash. It compares the modified ROM with the stock one: checksums, hangs, illegal instructions, new fault
codes, answers on K-line and CAN. It does **not** tell whether fuel and ignition values are safe for the engine.

```
python emulator/verify_rom.py --selftest
python emulator/test_stock.py
python emulator/test_gateway.py gateway.bin
```

Direct use, after the first run has built the binary:

```
~/.cache/legacy-emu/emu run rom/stock.bin --ms 2600 --engine 3000:300:600 --peek 0x80B092=0:2
```

| Option | Meaning |
|---|---|
| `--engine RPM[:START_MS[:RAMP_MS]]` | crank and cam signals |
| `--adc 1.2=700` | analog input, 0-1023 |
| `--can MS:ID:HEX`, `--can-every MS:ID:HEX[:COUNTER]` | CAN frames to the ECU |
| `--eeprom FILE`, `--eeprom-out FILE` | EEPROM contents |
| `--ports` | print output pin changes |
| `--peek ADDR=0:SIZE` | print a RAM value at the end |

Timing is approximate: one instruction takes one cycle. Compared with a boundary scan recording of the real ECU, P7.0, P7.1 and P21.2
toggle at the same moments. P13.7, P10.1, P15.5 and P14.2/3 move in the emulator but did not on the bench, where no sensors were connected.
