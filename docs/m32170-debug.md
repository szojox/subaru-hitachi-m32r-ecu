# M32170 debug port

Renesas documents the JTAG boundary scan but not the debug module. The register numbers below come from FastECU. How to use them was
found on a running ECU, so treat this as observed behaviour and not as a specification.

Instruction register: 6 bits. IDCODE = `03220039`.

## Halt

| Step | Register | Value |
|---|---|---|
| 1 | MDM_SETUP (0x0A, 2 bits) | 2 |
| 2 | MDM_CONTROL (0x09, 20 bits) | 0x00020 |
| 3 | MDM_CONTROL | 0xC0020 |

Bit 19 resets the CPU, bit 18 stops it in the debugger. The CPU is stopped when bit 6 reads 1 (whole value `CA040`).
Step 2 is needed to halt again: without it a CPU that runs code from RAM keeps running.
Removing the request does not start the ECU normally. Switch 12 V off and on instead.

## Memory access (debug DMA)

| Register | Number | Use |
|---|---|---|
| DMA_RADDR | 0x18, 32 bits | address |
| DMA_RDATA | 0x19, 32 bits | data |
| DMA_RTYPE | 0x1A, 3 bits | read 4 = word, 2 = halfword, 0 = byte; write 5, 3, 1 |
| DMA_ACCESS | 0x1B, 3 bits | 4 = start |

For byte and halfword writes put the value on all lanes. DMA works on flash, RAM and peripheral registers, also while the CPU runs
code from RAM.

## Running your own code

1. Shift a 32-bit instruction word into MON_CODE (0x10).
2. Write 8 to MON_ACCESS (0x13, 4 bits).
3. Do the same with a pair of NOPs, `7000F000`, after every word.

Load an address into R1 and feed `jmp r1` (`1FC1F000`), and the CPU runs a program from RAM.

## Flash

While the flash is in programming mode it does not answer debug DMA. Erase and program commands sent that way do nothing.
`tools/m32r_kernel.py` builds a small routine that runs from RAM and does it on the CPU, in the same order as the factory loader:
FENTRY 0-1, FPROT 0-1, FELEVEL 0, FRESET 1-0, then the commands from the Renesas manual (`2020`/`D0D0` erase, `4141` page,
`7070` status, `7171` lock bits, `FFFF` read).

No extra programming voltage or MOD1 trick was needed on this board. The FP pin reads high.

## CH347 notes

- TDI has to change half a clock step before TMS. When both rise together, TCK picks up a glitch and values whose top bits are `10`
  arrive damaged. It looks like a CPU that resets at random.
- Write every value twice and compare the echo before starting a write cycle. The tools do this.
- OpenOCD hung with this adapter, so the tools talk to the vendor DLL with command 0xD2.
