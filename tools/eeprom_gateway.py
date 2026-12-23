#!/usr/bin/env python3
"""Opens the factory EEPROM service of ECU 4B44307106 to CAN diagnostics. No map is changed.

    python eeprom_gateway.py input.bin output.bin

The stock program can read and write the whole EEPROM in blocks of 64 words (function 0x2FAF0), but the byte 0x106E3 turns
it off and nothing connects it to diagnostics. This patch turns it on and gives it numbers in the SSM address table (0x7C434):

    B8 00 02 00 cc      command: 01..04 = read block 0..3 into the buffer, 81..84 = write the buffer to block 0..3
    A8 00 00 02 00      00 when the command was taken          A8 00 00 02 81      00 when the EEPROM work is finished
    A8 00 00 02 82      00 = no error
    A8/B8 00 02 01..80  the buffer, 128 bytes, big endian words

Request on 7E0, answer on 7E8. The ignition must be on. Checksums are corrected.
Tested in the emulator only (emulator/test_gateway.py), not yet on a real ECU. Anyone on the CAN bus can use the service,
so put the normal program back afterwards.
"""
import os, struct, subprocess, sys

TABLE, IDX, STUB = 0x7C434, 0x200, 0x7E800


def patch(d):
    def put(a, new, old):
        if d[a:a + len(old)] != old:
            sys.exit("0x%X does not hold the stock contents, nothing written" % a)
        d[a:a + len(new)] = new
    w = lambda *x: b"".join(struct.pack(">I", i & 0xFFFFFFFF) for i in x)
    put(0x106E3, b"\x33", b"\x00")
    ptr = [0x805020] + list(range(0x804EF6, 0x804F76)) + [0x805019, 0x80501F]
    put(TABLE + 4 * IDX, w(*ptr), b"\xFF" * 4 * len(ptr))
    rel = lambda src, dst, bits: ((dst - src) >> 2) & ((1 << bits) - 1)
    # SSM B8 took only number 0x60 (beq r10, r7). Now also 0x200..0x280.
    put(0x787D0, w(0xFF000000 | rel(0x787D0, STUB, 24)), bytes.fromhex("BA070004"))
    put(STUB, w(0xBA070000 | rel(STUB, 0x787E0, 16),                 # beq  r10, r7, accept
                0x87AA0000 | (-IDX & 0xFFFF),                        # add3 r7, r10, #-0x200
                0x80570081,                                          # cmpui r7, #0x81
                0xFC000000 | rel(STUB + 12, 0x787E0, 24),            # bc   accept
                0xFF000000 | rel(STUB + 16, 0x787D4, 24)), b"\xFF" * 20)      # bra  refuse


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    d = bytearray(open(sys.argv[1], "rb").read())
    if len(d) != 0x80000:
        sys.exit("this is not a 512 KB ROM")
    patch(d)
    open(sys.argv[2], "wb").write(d)
    sys.exit(subprocess.call([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "fix_checksums.py"), sys.argv[2], sys.argv[2]]))
