#!/usr/bin/env python3
"""Check a modified ROM for ECU 4B44307106 before flashing.

    python verify_rom.py modified.bin            compare with ../rom/stock.bin
    python verify_rom.py --selftest              prove that the checker still catches known kinds of bad ROMs

Exit code 0 = no blocking problem found, 2 = do NOT flash. Runs on Windows (uses WSL) or on Linux.
"""
import os, re, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
STOCK = os.path.join(HERE, "..", "rom", "stock.bin")
SIZE = 0x80000
WIN = os.name == "nt"
# (first, end, excluded word, SUM address, XOR address); code at 0x7368 and 0x757C
SUMS = [("main", 0x0, 0x7FFF0, 0x10000, 0x7FFF0, 0x7FFF4), ("boot 0x6000-0x7FFF", 0x6000, 0x8000, None, 0x7FFE8, 0x7FFEC)]
RUN_MS = 3000   # the ROM self-check finishes at about 2.5 s


def wsl_path(p):
    p = os.path.abspath(p)
    return "/mnt/" + p[0].lower() + p[2:].replace("\\", "/") if WIN else p


def sh(script):
    cmd = ["wsl", "-e", "sh", "-c", script] if WIN else ["sh", "-c", script]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=170)
    return r.returncode, r.stdout + r.stderr


def emu(args):
    return sh("~/.cache/legacy-emu/emu " + args)


def sums(d):
    w = struct.unpack(">%dI" % (SIZE // 4), d)
    out = []
    for name, a, b, skip, sa, xa in SUMS:
        s = x = 0
        for i in range(a // 4, b // 4):
            if i * 4 != skip:
                s = (s + w[i]) & 0xFFFFFFFF
                x ^= w[i]
        out.append((name, s, w[sa // 4], x, w[xa // 4], sa, xa))
    return out


def q(p):
    return "'" + wsl_path(p).replace("'", "'\\''") + "'"


def parse_run(t):
    g = lambda p, d="": (re.search(p, t) or [None, d])[1]
    an = dict((k, int(v)) for k, v in re.findall(r"([A-Z_]+)=(\d+)", g(r"anomalies:(.*)")))
    return dict(state=g(r"RESULT (\w+)"), t=g(r"t=([\d.]+)ms"), why=g(r"why: (.*)"), an=an,
                dtc=set(g(r"stored_dtc:(.*)").split()), kline=bytes.fromhex(g(r"kline_tx:(.*)")), text=t)


SSM_INIT = "8010F001BF40"       # what a scanner sends first over the K-line


def ssm_ok(k, ecu_id):
    """Valid answer to SSM_INIT: header, length, checksum, and the ECU-ID of the ROM."""
    return (len(k) > 13 and k[:3] == bytes.fromhex("80F010") and len(k) == k[3] + 5 and k[4] == 0xFF
            and sum(k[:-1]) & 0xFF == k[-1] and k[8:13] == ecu_id)


# the same question over CAN (500 kbit/s, request 7E0, answer 7E8), then "send the rest"
CAN_ASK = " --can %d:7E0:01AA000000000000 --can %d:7E0:3000000000000000" % (RUN_MS - 900, RUN_MS - 850)


def can_answer(t):
    """Joined payload of the ISO-TP answer on 7E8, b'' if there is none."""
    out = b""
    for f in re.findall(r"\[can tx\] [\d.]+ 7E8((?: \w\w)+)", t):
        f = bytes.fromhex(f)
        out += f[2:] if f[0] >> 4 == 1 else f[1:] if f[0] >> 4 in (0, 2) else b""
    return out


def can_ok(t, ecu_id):
    a = can_answer(t)
    return a[:1] == b"\xEA" and a[4:9] == ecu_id


def check(path, ref_path=STOCK, quiet=False):
    say = (lambda *a: None) if quiet else print
    bad, warn = [], []
    d, o = open(path, "rb").read(), open(ref_path, "rb").read()
    say("ROM: %s" % os.path.basename(path))
    if len(d) != SIZE:
        say("FAIL size %d, expected %d" % (len(d), SIZE))
        return ["size"], []
    if d[0x80F8:0x80FD] != o[0x80F8:0x80FD]:
        bad.append("ECU-ID differs from the reference ROM")
    if d[0x7FFFC:] != bytes.fromhex("55AACC33"):
        bad.append("trailer 55AACC33 is missing: reset at 0x210 would not start the application")
    for name, s, ss, x, xs, sa, xa in sums(d):
        if (s, x) != (ss, xs):
            bad.append("%s checksum: SUM is %08X, stored %08X @%05X; XOR is %08X, stored %08X @%05X"
                       % (name, s, ss, sa, x, xs, xa))
    if d[0x8100:0x8102] != o[0x8100:0x8102]:
        bad.append("0x8100 is a signed calibration constant (read at 0x65DE0), not a checksum: %d -> %d"
                   % (struct.unpack(">h", o[0x8100:0x8102])[0], struct.unpack(">h", d[0x8100:0x8102])[0]))

    zeroed = [o[p:p + 2].hex() for p in range(0x7D234, 0x7D234 + 2 * 480, 2) if d[p:p + 2] == b"\0\0" != o[p:p + 2]]
    if zeroed:
        warn.append("fault codes set to 0000 in the table: P%s. The fault is still stored and still lights the MIL, "
                    "a scanner shows P0000" % ", P".join(zeroed))
    f, r = q(path), q(ref_path)
    with ThreadPoolExecutor(5) as ex:
        jp = ex.submit(emu, "pred %s" % f)
        jobs = {}
        for ign, port in (("on", "0x10"), ("off", "0")):
            ms = RUN_MS if ign == "on" else 600
            for who, p in (("new", f), ("ref", r)):
                ask = " --send 0@%d:%s" % (RUN_MS - 500, SSM_INIT) + CAN_ASK if ign == "on" else ""
                jobs[ign, who] = ex.submit(emu, "run %s --ms %d --anomalies 0 --port 2=%s%s" % (p, ms, port, ask))
        words = sorted({i & ~3 for i in range(SIZE) if d[i] != o[i]})
        jc = ex.submit(emu, "cov %s 1500" % r)
        cov = {int(x, 16) for x in jc.result()[1].split()}
        pred, runs = jp.result(), {k: parse_run(j.result()[1]) for k, j in jobs.items()}

    code = [a for a in words if a in cov]
    say("changed words: %d, of which executed by the stock ROM during boot: %d" % (len(words), len(code)))
    m = re.search(r"PRED_BAD (\d+)", pred[1])
    if not m:
        bad.append("the predicate test did not run: " + pred[1][-200:])
    for l in pred[1].splitlines():
        if "BAD " in l and l.startswith("PRED "):
            bad.append("condition function " + re.sub(r"^PRED (\d+) (\w+).*?BAD +", r"#\1 @\2: ", l))
    for ign in ("on", "off"):
        n, b = runs[ign, "new"], runs[ign, "ref"]
        if not n["state"] or b["state"] != "RUNNING":
            bad.append("boot test, ignition %s: emulator did not give a usable result (reference: %s)" % (ign, b["state"] or "none"))
            continue
        say("boot, ignition %-3s: %s for %s ms" % (ign, n["state"], n["t"]))
        if n["state"] != "RUNNING":
            bad.append("boot, ignition %s: stops - %s" % (ign, n["why"]))
        if ign == "on":
            if not ssm_ok(b["kline"], o[0x80F8:0x80FD]):
                bad.append("K-line test is not usable: the reference ROM did not answer either")
            elif not ssm_ok(n["kline"], d[0x80F8:0x80FD]):
                bad.append("no valid answer to an SSM scanner request on the K-line")
            else:
                say("K-line: answers the SSM request with ECU-ID %s" % n["kline"][8:13].hex().upper())
            if not can_ok(b["text"], o[0x80F8:0x80FD]):
                bad.append("CAN test is not usable: the reference ROM did not answer either")
            elif not can_ok(n["text"], d[0x80F8:0x80FD]):
                bad.append("no valid answer to an identification request over CAN")
            else:
                say("CAN: answers the identification request with ECU-ID %s" % can_answer(n["text"])[4:9].hex().upper())
        new = {k: v for k, v in n["an"].items() if k not in b["an"]}
        if new:
            bad.append("boot, ignition %s: faults that the stock ROM does not have: %s" % (ign, new))
        for c in sorted(n["dtc"] - b["dtc"]):
            (bad if c.startswith("P06") else warn).append("boot, ignition %s: ECU stores a new fault code %s" % (ign, c))
    for b in bad:
        say("  FAIL  " + b)
    for w in warn:
        say("  WARN  " + w)
    say("VERDICT: %s\n" % ("DO NOT FLASH" if bad else "no blocking problem found (emulation is not a full engine test)"))
    return bad, warn


def main():
    rc, t = sh("sh " + q(os.path.join(HERE, "build.sh")))
    if rc:
        sys.exit("build failed:\n" + t)
    if sys.argv[1:] == ["--selftest"]:
        ok, stock = True, open(STOCK, "rb").read()
        with tempfile.TemporaryDirectory() as tmp:
            hang, stale = bytearray(stock), bytearray(stock)
            hang[0x312C6:0x312CA] = bytes.fromhex("FE012DF5")      # a 32-bit BL that is not on a 4-byte boundary: this bricked a real ECU
            stale[0x8031] ^= 0x01                                   # calibration changed, checksums not corrected
            want = []
            for name, d, needle in (("stock", stock, None), ("unaligned patch", hang, "stops"), ("stale checksum", stale, "checksum")):
                f = os.path.join(tmp, name.replace(" ", "_") + ".bin")
                open(f, "wb").write(d)
                want.append((name, f, needle))
            with ThreadPoolExecutor(3) as ex:
                res = list(ex.map(lambda w: check(w[1], quiet=True)[0], want))
        for (name, f, needle), b in zip(want, res):
            print("%s: %s" % (name, "; ".join(b) or "no blocking problem"))
            good = not b if needle is None else any(needle in x for x in b)
            ok &= good
            print("selftest %-28s %s\n" % (name, "as expected" if good else "UNEXPECTED"))
        sys.exit(0 if ok else 1)
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.exit(2 if any([check(p)[0] for p in sys.argv[1:]]) else 0)


if __name__ == "__main__":
    main()
