# Recovery over JTAG

Needs Windows, Python 3 and the CH347 driver. Run the commands in `tools/`. Reading changes nothing in the ECU.

1. Check the connection. All 20 answers must be `03220039`.

   ```
   python m32r_jtag.py id
   ```

2. Read the whole flash and keep the file. It is your only way back.

   ```
   python m32r_jtag.py read dump.bin --compare ../rom/stock.bin
   ```

3. Read the EEPROM. This needs a flash that holds the 4B44307106 program, a broken patch elsewhere does not matter.

   ```
   python m32r_eeprom.py eeprom.bin
   ```

4. See what would be written. Only blocks that differ from your dump are listed.

   ```
   python m32r_flash.py write new.bin --backup dump.bin
   ```

5. Write it. Do not switch anything off until it says OK. A 64 KB block takes two to four minutes.

   ```
   python m32r_flash.py write new.bin --backup dump.bin --go
   ```

6. Read the flash again, compare, then switch 12 V off and on. The tools stop the CPU, so it only runs after a power cycle.

Block 0 (reset code and factory CAN loader, 0x0000-0x3FFF) is never written.

Tested so far on one ECU: 4B44307106. Other programs on the same CPU should read and write the same way. The EEPROM tool uses
functions of this program and refuses to run on another one.

| Symptom | Cause |
|---|---|
| adapter does not answer | driver missing, or DIP switches changed after USB was plugged in |
| all zeros or all F | no 12 V, a missing bridge, ground, or TRST low |
| answers vary | long wires, unshielded TDI, poor supply |
| IDCODE reads FFFFFFFE, but a scan without TDI gives 03220039 | TDI does not reach the CPU: broken wire, bad bridge A, or a short from TDI to TRST or 5 V |
