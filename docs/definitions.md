# Definitions for 4B44307106

CSV files with commas, UTF-8. Addresses are hexadecimal, data is big endian. The files hold addresses and meanings, not the contents of the ROM.

| File | Contents |
|---|---|
| `4B44307106.xdf` | TunerPro: 741 tables and 10 equipment options. Not opened in TunerPro itself yet |
| `maps.csv` | the same tables with axes, conversions, functions and results in RAM |
| `io.csv`, `can.csv`, `eeprom.csv` | pins, CAN frames, EEPROM layout, with the evidence for each |
| `ssm_parameters.csv`, `ssm_switches.csv` | SSM values and their RAM addresses |
| `dtc.csv` | 161 fault codes and the functions that set them |
| `equipment_options.csv` | 48 option bits at 0x8030-0x803B, 10 of them understood |
| `constants.csv` | 2921 single constants, most without a known meaning |
| `ram.csv`, `functions.csv` | 4475 variables and 1628 functions, only partly described |

Confidence of a table:

- **certain** (80): meaning and unit follow from the code or from an SSM parameter
- **probable** (597): follows from where it is used; the group is reliable, the detail may be wrong
- **unknown** (64): only the address and the reading function are known

For 115 tables the lookup was also run in the emulator and matched. That proves address, layout and axes, not the name.

Main conversions: base timing (x-80)*45/128 degrees before TDC, timing corrections x*45/128 degrees, lambda x/128, RPM axis x*50, load axis x*0.0302 g/rev, manifold pressure x*0.5333 kPa.
Some tables exist twice, for automatic and manual gearbox. The state of an input pin selects them.

After any change run `tools/fix_checksums.py`, then `emulator/verify_rom.py`.
