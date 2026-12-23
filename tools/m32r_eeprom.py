#!/usr/bin/env python3
"""Reads the serial EEPROM of ECU 4B44307106 over JTAG. READ ONLY: the only commands sent are "write disable" and "read".

    python m32r_eeprom.py eeprom.bin        256 words of 16 bits, big endian, read three times and compared

The EEPROM (Microwire, 8-bit address, 16-bit words) hangs on P15: CS P15.4, CLK P15.3, DI P15.2, DO P15.1. A short routine
in RAM sets these pins up like the stock ROM does and calls the ROM's own functions: 0x2E81C (write disable) and
0x2E78C (read word, address in R0). So the flash must hold a working 4B44307106 program.
"""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from m32r_flash import *

CODE, DONE, OUT, STACK, WORDS = 0x808000, 0x80A000, 0x809000, 0x80BF00, 256
ROM_READ, ROM_WRITE_DISABLE = 0x2E78C, 0x2E81C
CHECK = bytes.fromhex("2e7f287f5058501850 45f00088e0c000".replace(" ", ""))     # first instructions of 0x2E78C


def build():
    NOP = 0xF000
    w = []
    const = lambda d, v: w.extend((0xD0C00000 | d << 24 | v >> 16, 0x80E00000 | d << 24 | d << 16 | v & 0xFFFF))
    ldi = lambda d, v: w.append((0x6000 | d << 8 | v & 0xFF) << 16 | NOP)
    addi = lambda d, v: w.append((0x4000 | d << 8 | v & 0xFF) << 16 | NOP)
    mv = lambda d, s: w.append((0x1080 | d << 8 | s) << 16 | NOP)
    call = lambda r: w.append((0x1EC0 | r) << 16 | NOP)
    stb = lambda s, o, b: w.append(0xA0000000 | s << 24 | b << 16 | o)
    sth = lambda s, o, b: w.append(0xA0200000 | s << 24 | b << 16 | o)
    st = lambda s, o, b: w.append(0xA0400000 | s << 24 | b << 16 | o)
    const(15, STACK)
    const(4, 0x800000)
    ldi(0, 0)
    stb(0, 0x70F, 4)                                # P15 latch low first: CS inactive
    stb(0, 0x74F, 4)                                # P15 as plain port
    ldi(0, 1)
    stb(0, 0x745, 4)                                # PICNT: port inputs are disabled after reset
    ldi(0, 0x38)
    stb(0, 0x72F, 4)                                # CS, CLK, DI are outputs, DO stays an input
    const(1, ROM_WRITE_DISABLE)
    call(1)
    const(8, OUT)
    ldi(9, 0)
    const(10, WORDS)
    const(11, ROM_READ)
    loop = len(w)
    mv(0, 9)
    call(11)
    sth(0, 0, 8)
    addi(8, 2)
    addi(9, 1)
    w.append(0xB0100000 | 9 << 24 | 10 << 16 | (loop - len(w)) & 0xFFFF)          # bne r9, r10, loop
    ldi(0, 0)
    const(4, 0x800000)
    stb(0, 0x72F, 4)                                # all pins back to inputs
    const(1, DONE)
    const(0, 0xC0DE600D)
    st(0, 0, 1)
    w.append(0xFF000000)                            # stay here
    return b"".join(x.to_bytes(4, "big") for x in w)


def read_once(j):
    j.halt()
    if read(j, ROM_READ, 16)[:len(CHECK)] != CHECK:
        raise Fail("the flash has no EEPROM read function at 0x2E78C, this is another program")
    j.store(CODE, build())
    j.store(DONE, bytes(32))
    j.store(OUT, b"\xA5\x5A" * WORDS)
    j.jump(CODE)
    end = time.time() + 5
    while j.get(DONE) != 0xC0DE600D:
        if time.time() > end:
            raise Fail("the read routine did not finish")
    return read(j, OUT, 2 * WORDS)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if os.path.exists(sys.argv[1]):
        sys.exit("the file already exists: " + sys.argv[1])
    j = Flash()
    try:
        check_id(j)
        got = [read_once(j) for _ in range(3)]
    finally:
        j.close()
    if len(set(got)) != 1:
        raise Fail("the three reads differ, nothing saved")
    if len(set(got[0])) == 1:
        raise Fail("all bytes are %02X: the chip does not answer" % got[0][0])
    open(sys.argv[1], "wb").write(got[0])
    print("OK, three equal reads, %d bytes: %s" % (len(got[0]), sys.argv[1]))


if __name__ == "__main__":
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf8", errors="replace")
    try:
        main()
    except Fail as e:
        sys.exit("ERROR: %s" % e)
