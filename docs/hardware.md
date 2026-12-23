# Hardware: JTAG header N002

All steps with the ECU unplugged from the car. No 12 V while soldering.

## Pinout

| N002 | Signal | CPU pin | Bridge |
|---|---|---|---|
| 1 | TDO | 184 | E |
| 2 | TCK | 182 | D |
| 6 | TDI | 185 | A (R922) |
| 7 | TRST | 183 | B (R920) |
| 8 | TMS | 181 | C |
| 10 | GND | | |
| 5 | +5 V of the ECU | | leave open |
| 3, 4, 9 | not used | | leave open |

This is **not** the pin order of the usual Mitsubishi/Renesas SDI connector. Do not plug in a ready-made cable.

## 1. Five solder bridges

The resistors A to E between the header and the CPU are missing. Bridge each pair of pads with solder. The original 33 ohm parts
only damp reflections, which does not matter at this speed with short wires.

![Before](../images/02_n002_before.jpg)

Do not touch the empty pads between "202" and "103" above C: that is a capacitor position from TRST to ground, and a bridge there
turns JTAG off. The parts marked 202 and 103 stay.

## 2. Six wires

![Bridges and wires](../images/03_n002_bridges_and_wires.jpg)

Keep the wires at 10-15 cm. Wrap the TDI wire in foil that is connected to ground: without it some data arrived damaged.

## 3. Adapter

Tested with the Waveshare USB to UART/I2C/SPI/JTAG adapter (WCH **CH347**).

- Mode M3: both DIP switches ON. They are read only when USB is plugged in.
- Level switch at **5 V**. The CPU runs at 5 V.
- 12-pin socket. Upper row: VCC, SCL, VCC, TDI, TCK, TRST. Lower row: GND, SDA, GND, TDO, TMS, NC.
- Connect name to name, nothing is crossed. Leave VCC open.
- Windows needs the CH347 driver from Waveshare or WCH.

A 2 k resistor on the board holds TRST low. The adapter has to pull it high, and it does.

## 4. Power, 12 V

Source of the pinout: PCMflash module 16 manual, drawing "HITACHI WA12212970". Confirmed on this board.

| Signal | ECU connector pins |
|---|---|
| +12 V | T3:3 and T3:6 |
| GND | T2:3 and T2:22 |
| CAN-L / CAN-H | T2:2 / T2:1 |
| K-line | T2:30 |

The look-alike ECU with an SH7058 CPU has **ground** on T3:6. Check which one you have.

Use a decent bench supply. A small wall adapter caused read errors at 100 Hz here.
