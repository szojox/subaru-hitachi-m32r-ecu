#!/usr/bin/env python3
"""Checks the ROM made by tools/eeprom_gateway.py in the emulator: whole EEPROM read and one block written over CAN.

    python test_gateway.py patched.bin        uses random EEPROM contents, takes about a minute
"""
import os, random, re, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from verify_rom import HERE, emu, q, sh

STEP = 25                                       # ms between requests, the ECU needs about 20
frame = lambda ms, h: " --can %g:7E0:%s" % (ms, (h + "0" * 16)[:16])


def answers(t):
    return [bytes.fromhex(x.replace(" ", "")) for x in re.findall(r"\] [\d.]+ 7E8 ((?:[0-9A-F]{2} ?)+)", t)]


def read_half(rom, ee, half):
    """Half a block: command, three status bytes, 64 data bytes."""
    a = frame(1500, "05B8000200%02X" % (half // 2 + 1)) + "".join(frame(1800 + STEP * i, "05A80000%04X" % n) for i, n in enumerate((0x200, 0x281, 0x282)))
    a += "".join(frame(1900 + STEP * i, "05A80000%04X" % (0x201 + 64 * (half % 2) + i)) for i in range(64))
    r = answers(emu("run %s --ms %d --anomalies 0 --eeprom %s%s" % (q(rom), 1950 + STEP * 64, q(ee), a))[1])
    ok = len(r) == 68 and r[0][1] == 0xF8 and all(x[1] == 0xE8 for x in r[1:]) and not any(x[2] for x in r[1:4])
    return bytes(x[2] for x in r[4:]) if ok else b"%d answers" % len(r)


def write_block(rom, ee, out, block, data):
    a = "".join(frame(1300 + STEP * i, "05B800%04X%02X" % (0x201 + i, data[i])) for i in range(128)) + frame(4600, "05B8000200%02X" % (0x81 + block))
    return emu("run %s --ms 6000 --anomalies 0 --eeprom %s --eeprom-out %s%s" % (q(rom), q(ee), q(out), a))[1]


def main():
    rc, t = sh("sh " + q(os.path.join(HERE, "build.sh")))
    if rc:
        sys.exit("build failed:\n" + t)
    rom, rnd = os.path.abspath(sys.argv[1]), random.Random(5)
    with tempfile.TemporaryDirectory() as tmp:
        ee, out = os.path.join(tmp, "in.bin"), os.path.join(tmp, "out.bin")
        old, new = rnd.randbytes(512), rnd.randbytes(128)
        open(ee, "wb").write(old)
        with ThreadPoolExecutor(4) as ex:
            w = ex.submit(write_block, rom, ee, out, 3, new)
            got = list(ex.map(lambda h: read_half(rom, ee, h), range(8)))
            text = w.result()
        res = open(out, "rb").read()
    bad = 0
    for h, g in enumerate(got):
        ok = g == old[64 * h:64 * h + 64]; bad += not ok
        print("%-4s read words %02X-%02X" % ("ok" if ok else "FAIL", 32 * h, 32 * h + 31), "" if ok else g[:20])
    ok = res[384:] == new; bad += not ok
    print("%-4s write words C0-FF" % ("ok" if ok else "FAIL"), re.search(r"eeprom: .*", text)[0])
    print("     other words changed by the stock program itself:", ["%02X" % i for i in range(192) if res[2 * i:2 * i + 2] != old[2 * i:2 * i + 2]])
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
