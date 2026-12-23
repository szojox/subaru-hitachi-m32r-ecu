#!/usr/bin/env python3
"""Runs the stock ROM of ECU 4B44307106 with synthetic signals and checks what it makes of them.

    python test_stock.py [rom.bin]

Covers the crank wheel and cam decoder, analog inputs, vehicle speed over CAN, identification over CAN and the periodic
CAN frames. Each line is one statement from the definitions, checked against the original code.
"""
import os, re, sys
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from verify_rom import HERE, STOCK, can_answer, emu, q, sh

ROM = q(sys.argv[1] if len(sys.argv) > 1 else STOCK)
BUS = "--can-every 10:512:0000%s00000000:5 --can-every 10:513:0000000000000000 --can-every 10:501:0000000000000000:5"
RPM, SYNC_ERR = 0x80B092, 0x804399


def run(ms, args, peeks=()):
    t = emu("run %s --ms %d --anomalies 0 %s %s" % (ROM, ms, args, " ".join("--peek 0x%X=0:%d" % p for p in peeks)))[1]
    return [int(x) for x in re.findall(r"peek \w+ = (\d+)", t)], t


def rpm(n):
    (v, err), t = run(2600, "--engine %d:300:600" % n, ((RPM, 2), (SYNC_ERR, 1)))
    return "crank 36-2-2-2 and cams at %d rpm" % n, abs(v / 4 - n) <= n * 0.003 and err == 0, "%.1f rpm, sync errors %d" % (v / 4, err)


def reverse(_):
    (v,), t = run(2600, "--engine 1000:300:600 --crank-reverse", ((RPM, 2),))
    return "wheel turned the wrong way is not accepted", abs(v / 4 - 1000) > 100, "%.1f rpm instead of 1000" % (v / 4)


def speed(raw):
    (v,), t = run(1700, BUS % ("%02X%02X" % (raw & 255, raw >> 8)), ((0x80B12D, 1),))
    return "vehicle speed, CAN 512 bytes 2-3 = %d" % raw, abs(v - raw * 0.05625) <= 1, "%d km/h, expected %.1f" % (v, raw * 0.05625)


# channel, RAM, name, expected value for a 10-bit reading
ANALOG = [("1.2", 0x80B12B, "battery voltage", lambda x: x / 4), ("0.3", 0x80B112, "rear O2 heater current", lambda x: x / 4),
          ("1.5", 0x80B175, "air flow sensor voltage", lambda x: x / 4), ("1.6", 0x80B15B, "accelerator pedal, main", lambda x: x / 4),
          ("1.8", 0x80B15C, "accelerator pedal, sub", lambda x: x / 4), ("1.10", 0x80B161, "throttle position, main", lambda x: x / 4),
          ("1.12", 0x80B162, "throttle position, sub (inverted)", lambda x: 255 - x / 4)]
FALLING = [("0.0", 0x80B126, "coolant temperature"), ("0.1", 0x80B135, "intake air temperature")]


def analog(c):
    ch, a, name, f = c
    got = [run(1500 if ch == "1.5" else 700, "--adc %s=%d" % (ch, x), ((a, 1),))[0][0] for x in (300, 700)]   # air flow is filtered
    return "AD%s = %s" % (ch, name), all(abs(g - f(x)) <= 2 for g, x in zip(got, (300, 700))), "%s" % got


def falling(c):
    ch, a, name = c
    got = [run(900, "--adc %s=%d" % (ch, x), ((a, 1),))[0][0] for x in (300, 500, 700)]
    return "AD%s = %s (NTC)" % (ch, name), got[0] > got[1] > got[2], "%s degC" % [g - 40 for g in got]


def can(_):
    t = run(2300, "--can 2000:7E0:01AA000000000000 --can 2050:7E0:3000000000000000 --can 1500:7E0:0209040000000000 --can 1550:7E0:3000000000000000")[1]
    a = can_answer(t)
    ids = {i: len(re.findall(r"\] [\d.]+ %s " % i, t)) for i in ("410", "411", "412", "600")}
    good = b"D1624EC3" in a and bytes.fromhex("4B44307106") in a and all(abs(ids[i] - 230) <= 2 for i in ("410", "411", "412")) and abs(ids["600"] - 46) <= 2
    return "CAN identification and frames 410-412 every 10 ms, 600 every 50 ms", good, "%s" % ids


def main():
    rc, t = sh("sh " + q(os.path.join(HERE, "build.sh")))
    if rc:
        sys.exit("build failed:\n" + t)
    jobs = [(rpm, n) for n in (800, 3000, 6000)] + [(reverse, 0)] + [(speed, r) for r in (500, 2000)] + [(can, 0)]
    jobs += [(analog, c) for c in ANALOG] + [(falling, c) for c in FALLING]
    bad = 0
    with ThreadPoolExecutor(4) as ex:
        for name, ok, info in ex.map(lambda j: j[0](j[1]), jobs):
            bad += not ok
            print("%-4s %-70s %s" % ("ok" if ok else "FAIL", name, info), flush=True)
    print("%d of %d passed" % (len(jobs) - bad, len(jobs)))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
