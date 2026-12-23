#!/usr/bin/env python3
"""Recalculate the real ROM checksums of ECU 4B44307106 after an edit (for example in TunerPro).

    python fix_checksums.py input.bin output.bin

Writes SUM/XOR at 0x7FFF0/0x7FFF4 (0..0x7FFEF without the word at 0x10000) and SUM/XOR of the boot block
0x6000-0x7FFF at 0x7FFE8/0x7FFEC. Then check the result: python ..\\emulator\\verify_rom.py output.bin
"""
import struct, sys

if len(sys.argv) != 3:
    sys.exit(__doc__)
d = bytearray(open(sys.argv[1], "rb").read())
if len(d) != 0x80000 or d[0x7FFFC:] != bytes.fromhex("55AACC33"):
    sys.exit("this is not a full 512 KB ROM of this ECU")


def sums(a, b, skip=None):
    s = x = 0
    for i in range(a, b, 4):
        if i != skip:
            w, = struct.unpack_from(">I", d, i)
            s = (s + w) & 0xFFFFFFFF
            x ^= w
    return struct.pack(">II", s, x)


old = bytes(d)
d[0x7FFE8:0x7FFF0] = sums(0x6000, 0x8000)      # this block is inside the main range, so it goes first
d[0x7FFF0:0x7FFF8] = sums(0, 0x7FFF0, 0x10000)
open(sys.argv[2], "wb").write(d)
print("changed" if bytes(d) != old else "checksums were already correct",
      "SUM %s XOR %s" % (d[0x7FFF0:0x7FFF4].hex().upper(), d[0x7FFF4:0x7FFF8].hex().upper()))
