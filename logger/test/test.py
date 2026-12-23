"""Logger test without a car: a real ROM in the emulator plus a fake J2534 interface.
  python -X utf8 test.py [values|zero|obd|dropout|choice] [rom]      (first build.ps1 here, it fills out/; the ROM defaults to rom/stock.bin)
values: every CSV column is compared with the variable inside the running ECU program that it comes from; zero: the ECU gets a fault bit in the
byte that the logger relies on; obd: the ECU refuses SSM; dropout: the ECU disappears and returns = a new file;
choice: list of interfaces from the registry, remembered choice."""
import csv, glob, os, queue, re, shutil, socket, subprocess, sys, tempfile, threading, time
HERE = os.path.dirname(os.path.abspath(__file__)); W = os.path.join(HERE, "out"); sys.path.insert(0, os.path.join(HERE, "..", "..", "emulator"))
from verify_rom import STOCK, q as quote, sh
what = sys.argv[1] if len(sys.argv) > 1 else "values"; rom = quote(sys.argv[2] if len(sys.argv) > 2 else STOCK)
# a warm engine at 3000 rpm, 80 km/h, closed loop, IAM 12 of 16, every fine knock cell at -2 degrees
CAR = ("--engine 3000:300:600 --can-every 10:512:00008F0500000000:5 --can-every 10:513:0000000000000000 --can-every 10:501:0000000000000000:5 "
       "--adc 1.5=500 --adc 1.2=700 --adc 0.0=300 --adc 0.1=500 --adc 1.0=500 --adc 1.3=427 --adc 1.6=300 --adc 1.8=300 --hold 0x805DCF=0 --hold 0x805C82=0 --hold 0x805C83=0 "
       "--hold 0x804121=0x14 --hold 0x80510C=0 --hold 0x80B4F3=12 --hold 0x80B544=17 --hold 0x804280=300:2 "
       + " ".join("--hold 0x%X=0xF8F8F8F8:4" % (b + i) for b in (0x80B414, 0x80B3D4) for i in range(0, 64, 4)))
s8 = lambda x: x - 256 if x > 127 else x
LAM = lambda x: (x + 32768) / 65536
# column, [(variable, size)], conversion of the variable (from docs/software.md, not from the logger), tolerance = one count of the logged byte
P = [("engine speed [rpm]", [], lambda: 3000, 3), ("vehicle speed [km/h]", [], lambda: 0x58F * 0.05625, 1), ("pedal [%]", [(0x8055A8, 2)], lambda x: x / 7, .8), ("throttle [%]", [(0x8055C6, 2)], lambda x: x / 7, .8),
     ("air flow [g/s]", [(0x805B62, 2)], lambda x: x / 300, .02), ("air flow meter [V]", [(0x805B54, 2)], lambda x: x * .005, .03), ("manifold pressure [kPa]", [(0x8043E4, 2)], lambda x: x / 240, 1),
     ("atmospheric pressure [kPa]", [(0x80B456, 1)], lambda x: (25600 + 96 * x) / 480, 1), ("lambda SSM", [(0x804A90, 2)], LAM, .009), ("lambda", [(0x804A90, 2)], LAM, .002), ("open loop lambda target (1 = closed loop)", [(0x805CE6, 1), (0x804A98, 2)], lambda c, x: 1 if c else LAM(x), .002),
     ("fuel correction [%]", [(0x804872, 2)], lambda x: x / 327.68 - 100, .9), ("fuel learning [%]", [(0x804542, 1)], lambda x: x / 1.28 - 100, .1), ("injection [ms]", [(0x804D2C, 2)], lambda x: x * .004, .27),
     ("ignition timing [deg]", [(0x805EA5, 1)], s8, .1), ("IAM (1 = no knock)", [(0x80B4F3, 1)], lambda x: x / 16, .01), ("learned knock correction [deg]", [(0x8042C5, 1)], lambda x: s8(x) / 4, .3),
     ("timing advance with learning [deg]", [(0x8042C7, 1), (0x8042C5, 1)], lambda a, x: a + s8(x) / 4, .3), ("cam angle right [deg]", [(0x80B16C, 1)], lambda x: x - 50, .1), ("cam angle left [deg]", [(0x80B16B, 1)], lambda x: x - 50, .1),
     ("cam valve duty right [%]", [(0x805AC2, 2)], lambda x: x / 33.33, .5), ("cam valve duty left [%]", [(0x805AC0, 2)], lambda x: x / 33.33, .5), ("EGR valve [steps]", [(0x80B544, 1)], lambda x: x, 0),
     ("coolant [C]", [(0x80B127, 1)], lambda x: x - 50, .1), ("intake air [C]", [(0x8043BC, 1)], lambda x: x - 50, .1), ("battery [V]", [(0x8042AE, 2)], lambda x: x * .02, .13), ("rear O2 [V]", [(0x8042A4, 2)], lambda x: x * .005, .01)]


class Car:
    """The emulator in real time, and a TCP server that does the ISO-TP framing like a J2534 interface."""
    def __init__(s, port=0):
        s.p = subprocess.Popen((["wsl", "-e"] if os.name == "nt" else []) + ["sh", "-c", "exec ~/.cache/legacy-emu/emu serve %s %s" % (rom, CAR)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        s.rx = queue.Queue(); s.pk = queue.Queue(); s.asked = []; threading.Thread(target=s.read, daemon=True).start()
        while s.peek(0x804280, 2) is None or s.rpm() < 11900: time.sleep(.2)
        s.srv = socket.socket(); s.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.srv.bind(("127.0.0.1", port)); s.srv.listen(1); s.port = s.srv.getsockname()[1]; s.conn = None
        threading.Thread(target=s.serve, daemon=True).start()
    def rpm(s): return s.peek(0x80B092, 2) or 0
    def read(s):
        for l in s.p.stdout:
            w = l.decode().split()
            if w[:1] == ["[peek]"]: s.pk.put(int(w[3]))
            elif w[:2] == ["[can", "tx]"] and w[3] == "7E8": s.rx.put(bytes.fromhex("".join(w[4:])))
    def line(s, t): s.p.stdin.write(t.encode() + b"\n"); s.p.stdin.flush()
    def peek(s, a, n):
        s.line("P 0x%X=0:%d" % (a, n))
        try: return s.pk.get(timeout=8)
        except queue.Empty: return None
    def frame(s, d): s.line("7E0 " + d.ljust(8, b"\0").hex())
    def ask(s, d, t=2):
        while not s.rx.empty(): s.rx.get()
        try:
            if len(d) < 8: s.frame(bytes([len(d)]) + d)
            else:
                s.frame(bytes([0x10 | len(d) >> 8, len(d) & 255]) + d[:6]); f = s.rx.get(timeout=t)
                if f[0] >> 4 != 3 or f[1]: return b""                       # this ECU takes the whole request in one block
                for n, i in enumerate(range(6, len(d), 7), 1): s.frame(bytes([0x20 | n & 15]) + d[i:i + 7])
            f = s.rx.get(timeout=t)
            if f[0] >> 4 == 0: return f[1:1 + f[0]]
            n = (f[0] & 15) << 8 | f[1]; o = f[2:]; s.frame(b"\x30\0\0")
            while len(o) < n: o += s.rx.get(timeout=t)[1:]
            return o[:n]
        except queue.Empty: return b""
    def serve(s):
        while True:
            try:
                s.conn = c = s.srv.accept()[0]; c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); f = c.makefile("rb")
                while len(h := f.read(2)) == 2:
                    d = f.read(h[0] << 8 | h[1]); r = s.ask(d); s.asked.append((d, r)); c.sendall(bytes([len(r) >> 8, len(r) & 255]) + r)
            except OSError:
                if s.srv.fileno() < 0: return
    def kill(s):
        s.srv.close()
        if s.conn:
            try: s.conn.shutdown(socket.SHUT_RDWR)
            except OSError: pass
        s.p.stdin.close(); s.p.wait(10)


T = tempfile.mkdtemp(prefix="logger_"); [shutil.copy(f, T) for f in glob.glob(os.path.join(W, "*.*"))]; EXE = os.path.join(T, "Logger.exe"); DLL = os.path.join(T, "FakeJ2534.dll")
def start(*a, we=None, **env): return subprocess.Popen([EXE, *a], env=dict(os.environ, FAKE_J2534_PORT=str(car.port), **env), stdin=subprocess.PIPE if we is not None else subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
def text_of(p, we=None, t=70): return p.communicate(we, timeout=t)[0].decode("cp852", "replace")
def files(): return sorted(glob.glob(os.path.join(T, "logs", "*.csv")))
def load(f):
    R = list(csv.reader(open(f, encoding="utf-8-sig"))); assert len(R) > 1 and all(len(x) == len(R[0]) for x in R), "wrong number of columns"; return R[0], R[1:]
def show(out): print("\n".join(x for x in out.replace("\r", "\n").split("\n") if "|" not in x and x.strip()))
def compare(only=lambda k: True):
    """Runs the logger and reads the variables of the ECU at the same time."""
    p = start("--dll", DLL, "--seconds", "14", **({"FAKE_NO_SSM": "1"} if what == "obd" else {})); time.sleep(6); seen = {k: [] for k, *_ in P}; now = lambda: time.strftime("%H:%M:%S"); t0 = now()      # the simulated engine settles first
    for _ in range(14):
        time.sleep(.3)
        for k, v, f, tol in P: seen[k].append(f(*[car.peek(*x) for x in v]))
    t1 = now(); show(text_of(p)); H, D = load(files()[-1]); errors = 0; n = len(D); s = [float(x[0]) for x in D]; D = [x for x in D if t0 < x[1] < t1]
    for k, v, f, tol in P:
        c = [float(x[H.index(k)]) for x in D if x[H.index(k)] != ""]; lo, hi = min(seen[k]), max(seen[k])
        if not only(k): errors += bool(c); continue
        bad = len(c) < len(D) or min(c) < lo - tol - 1e-6 or max(c) > hi + tol + 1e-6; errors += bad
        print("%-5s %-42s ECU %-18s CSV %s" % ("FAIL" if bad else "ok", k, "%.3f..%.3f" % (lo, hi), "%g..%g (%d of %d)" % (min(c), max(c), len(c), len(D)) if c else "empty"))
    print("samples per second: %.1f" % (n / s[-1]), "| rows compared:", len(D), "| requests without a reply:", sum(not r for _, r in car.asked)); return errors + (len(D) < 5)
car = None; errors = 0
rc, t = sh("sh " + quote(os.path.join(HERE, "..", "..", "emulator", "build.sh")))
if rc: sys.exit("the emulator did not build:\n" + t)
try:
    car = Car()
    if what == "values": errors = compare()
    elif what == "obd":
        P = [(k, v, lambda x: x * 85 / 25600, t) if k.startswith("air flow [") else (k, v, f, t) for k, v, f, t in P]     # code 0x3F468
        OBD = ("engine speed", "vehicle speed", "air flow [", "manifold", "ignition", "fuel ", "coolant", "intake", "open loop lambda"); errors = compare(lambda k: k.startswith(OBD) or k == "lambda")
    elif what == "zero":
        car.line("H 0x8041CC=0x10:1"); time.sleep(1); p = start("--dll", DLL, "--seconds", "9"); time.sleep(5); car.line("H 0x8041CD=0x01:1"); show(text_of(p)); H, D = load(files()[0])
        used = []; [used.append(d[3] << 8 | d[4]) for d, r in car.asked if d[0] == 0xA8 and len(d) > 9 and r[:1] == b"\xe8" and (d[3] << 8 | d[4]) not in used]
        refused = sum(r[:1] == b"\x7f" for d, r in car.asked); empty = sum(x[H.index("engine speed [rpm]")] == "" for x in D)
        print("first addresses used:", ["%03X" % u for u in used], "| refused requests:", refused, "| rows:", len(D), "without SSM values:", empty); errors = (used != [0x124, 0x09C]) + (refused != 1) + (empty > 1) + (len(D) < 20)
    elif what == "dropout":
        def rows(n):                                  # rows in the n-th file so far; the logger still writes to it
            f = files(); return len(open(f[n], encoding="utf-8-sig").readlines()) - 1 if len(f) > n else -1
        def wait(ok, t=40):
            z = time.time()
            while not ok() and time.time() - z < t: time.sleep(.2)
            return ok()
        p = start("--dll", DLL); o = []; threading.Thread(target=lambda: [o.append(x) for x in p.stdout], daemon=True).start()
        try:
            a = wait(lambda: rows(0) >= 5); port = car.port; car.kill(); time.sleep(5); n1 = len(files()); l1 = len(load(files()[0])[1])      # the file must be closed and complete now
            car = Car(port); b = wait(lambda: rows(1) >= 5); errors += (not a) + (not b) + (n1 != 1) + (len(files()) != 2); print("files after the dropout:", n1, "rows:", l1, "| after the return:", len(files()), "rows so far:", rows(1))
        finally: p.kill(); time.sleep(.5)
        if errors: print(o)
    elif what == "choice":
        import winreg as w
        K = r"SOFTWARE\PassThruSupport.04.04"; H = w.HKEY_CURRENT_USER
        try: w.CloseKey(w.OpenKey(H, K)); sys.exit("the registry key already exists, not touching it")
        except FileNotFoundError: pass
        def add(n):
            with w.CreateKey(H, K + "\\" + n) as k: w.SetValueEx(k, "Name", 0, w.REG_SZ, n); w.SetValueEx(k, "FunctionLibrary", 0, w.REG_SZ, DLL); w.SetValueEx(k, "ISO15765", 0, w.REG_DWORD, 1)
        added = []
        try:
            for n in ("Test A", "Test B"): added.append(n); add(n)
            have = subprocess.run([EXE, "--list"], capture_output=True, text=True).stdout; b = text_of(start("--seconds", "2", we=b""), b"99\r\n%d\r\n" % (1 + [x.split(" | ")[0] for x in have.splitlines() if " | " in x].index("Test B"))); ok1 = "Connected: Test B" in b
            c = text_of(start("--seconds", "2")); ok2 = "Number and Enter" not in c and "Connected: Test B" in c; errors = 2 - ok1 - ok2
            print("chosen from the list (wrong number first):", ok1, "| next start remembers:", ok2); print(b[:900] + c[:500] if errors else "")
        finally:
            for n in added:
                try: w.DeleteKey(H, K + "\\" + n)
                except OSError: pass
            try: w.DeleteKey(H, K)
            except OSError: pass
    else: sys.exit(__doc__)
finally:
    if car: car.kill()
    time.sleep(.3); shutil.rmtree(T, ignore_errors=True)
print(what, "ERRORS:", errors); sys.exit(errors > 0)
