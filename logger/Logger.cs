// CAN logger for ROM 4B44307106 (CALID D1624EC3T): J2534 -> CSV. It only reads, nothing in the ECU is changed.
// Build with build.ps1 (the compiler that comes with Windows, C# 5, 32 bit because J2534 drivers are 32 bit).
using System; using System.Collections.Generic; using System.Diagnostics; using System.Globalization; using System.IO; using System.Linq;
using System.Runtime.InteropServices; using System.Text; using System.Threading; using Microsoft.Win32;

class LogError : Exception { public LogError(string s) : base(s) { } }

/// One CSV column. SSM address (0x000-0x34F) and conversion were read from the ROM code: value = raw * Scale + Offset. A negative address is an OBD PID.
class Col
{
    public string Name, Fmt; public int Addr, Bytes; public double Scale, Offset, Value = double.NaN;
    public Col(int addr, int bytes, double scale, double offset, string fmt, string name) { Addr = addr; Bytes = bytes; Scale = scale; Offset = offset; Fmt = fmt; Name = name; }
}

class J2534 : IDisposable
{
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr LoadLibraryEx(string n, IntPtr z, uint f);
    [DllImport("kernel32", CharSet = CharSet.Ansi)] static extern IntPtr GetProcAddress(IntPtr h, string n);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DOpen(IntPtr n, out uint d);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DClose(uint d);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DConnect(uint d, uint p, uint f, uint b, out uint c);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DMsgs(uint c, IntPtr m, ref uint n, uint t);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DFilter(uint c, uint t, IntPtr m, IntPtr p, IntPtr f, out uint id);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DIoctl(uint c, uint id, IntPtr i, IntPtr o);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DErr(IntPtr s);
    const uint ISO15765 = 6, PAD = 0x40; const int MSG = 6 * 4 + 4128;
    static readonly Dictionary<string, IntPtr> libs = new Dictionary<string, IntPtr>();
    IntPtr h; uint dev, ch; bool opened, connected; IntPtr tx, rx; DMsgs read, write; DIoctl ioctl; DErr err;

    T F<T>(string n) where T : class { IntPtr p = GetProcAddress(h, n); if (p == IntPtr.Zero) throw new LogError("the driver has no function " + n); return (T)(object)Marshal.GetDelegateForFunctionPointer(p, typeof(T)); }
    void Ok(int r, string what)
    {
        if (r == 0) return; string s = "";
        try { IntPtr b = Marshal.AllocHGlobal(512); for (int i = 0; i < 512; i++) Marshal.WriteByte(b, i, 0); if (err != null && err(b) == 0) s = Marshal.PtrToStringAnsi(b); Marshal.FreeHGlobal(b); } catch { }
        throw new LogError(what + ": code " + r + (s != "" ? " (" + s + ")" : ""));
    }
    static IntPtr Msg(uint id, byte[] d)
    {
        IntPtr m = Marshal.AllocHGlobal(MSG); for (int i = 0; i < 24; i += 4) Marshal.WriteInt32(m, i, 0); Fill(m, id, d); return m;
    }
    static void Fill(IntPtr m, uint id, byte[] d)
    {
        Marshal.WriteInt32(m, 0, (int)ISO15765); Marshal.WriteInt32(m, 4, 0); Marshal.WriteInt32(m, 8, (int)PAD); Marshal.WriteInt32(m, 16, 4 + d.Length); Marshal.WriteInt32(m, 20, 0);
        for (int i = 0; i < 4; i++) Marshal.WriteByte(m, 24 + i, (byte)(id >> 24 - 8 * i)); Marshal.Copy(d, 0, IntPtr.Add(m, 28), d.Length);
    }
    public J2534(string dll)
    {
        try
        {
            if (!libs.TryGetValue(dll, out h)) { h = LoadLibraryEx(dll, IntPtr.Zero, 8); if (h == IntPtr.Zero) throw new LogError("cannot load " + dll + " (error " + Marshal.GetLastWin32Error() + ")"); libs[dll] = h; }
            try { err = F<DErr>("PassThruGetLastError"); } catch (LogError) { }
            read = F<DMsgs>("PassThruReadMsgs"); write = F<DMsgs>("PassThruWriteMsgs"); ioctl = F<DIoctl>("PassThruIoctl");
            Ok(F<DOpen>("PassThruOpen")(IntPtr.Zero, out dev), "the interface does not answer"); opened = true;
            Ok(F<DConnect>("PassThruConnect")(dev, ISO15765, 0, 500000, out ch), "cannot open CAN"); connected = true;
            IntPtr a = Msg(0xFFFFFFFF, new byte[0]), b = Msg(0x7E8, new byte[0]), c = Msg(0x7E0, new byte[0]); uint id;
            try { Ok(F<DFilter>("PassThruStartMsgFilter")(ch, 3, a, b, c, out id), "CAN filter"); } finally { Marshal.FreeHGlobal(a); Marshal.FreeHGlobal(b); Marshal.FreeHGlobal(c); }
            tx = Msg(0x7E0, new byte[0]); rx = Msg(0, new byte[0]);
        }
        catch { Dispose(); throw; }
    }
    /// Request to the engine ECU (7E0) and its reply (7E8). null = silence. A refusal (7F) is returned as it is.
    public byte[] Ask(byte[] q, int ms)
    {
        ioctl(ch, 8, IntPtr.Zero, IntPtr.Zero);                       // CLEAR_RX_BUFFER: keep only fresh replies
        Fill(tx, 0x7E0, q); uint n = 1; int r = write(ch, tx, ref n, 500); if (r == 9 || r == 0x10) return null; Ok(r, "sending");
        var z = Stopwatch.StartNew();
        while (z.ElapsedMilliseconds < ms)
        {
            n = 1; r = read(ch, rx, ref n, (uint)Math.Max(1, ms - z.ElapsedMilliseconds)); if (r == 9 || r == 0x10 || (r == 0 && n == 0)) continue; Ok(r, "receiving");
            int st = Marshal.ReadInt32(rx, 4), len = Marshal.ReadInt32(rx, 16); if ((st & 0xB) != 0 || len <= 4 || len > 4128) continue;      // echo, start of frame, transmit confirmation
            var d = new byte[len - 4]; Marshal.Copy(IntPtr.Add(rx, 28), d, 0, d.Length);
            if (d[0] == 0x7F && d.Length >= 3 && d[1] == q[0]) { if (d[2] == 0x78) { z.Restart(); continue; } return d; }
            if (d[0] == (byte)(q[0] + 0x40)) return d;
        }
        return null;
    }
    /// Like Ask, but a lost reply is requested once more: a short wait first, then a long one.
    public byte[] AskTwice(byte[] q, int shortMs, int longMs) { return Ask(q, shortMs) ?? Ask(q, longMs); }
    public void Dispose()
    {
        try { if (connected) F<DClose>("PassThruDisconnect")(ch); } catch { } connected = false;
        try { if (opened) F<DClose>("PassThruClose")(dev); } catch { } opened = false;
        if (tx != IntPtr.Zero) { Marshal.FreeHGlobal(tx); tx = IntPtr.Zero; } if (rx != IntPtr.Zero) { Marshal.FreeHGlobal(rx); rx = IntPtr.Zero; }
    }
}

static class Logger
{
    static readonly Col[] K = {
        new Col(0x00E, 2, 0.25, 0, "0", "engine speed [rpm]"), new Col(0x010, 1, 1, 0, "0", "vehicle speed [km/h]"), new Col(0x029, 1, 100 / 255.0, 0, "0.0", "pedal [%]"), new Col(0x015, 1, 100 / 255.0, 0, "0.0", "throttle [%]"),
        new Col(0x013, 2, 0.01, 0, "0.00", "air flow [g/s]"), new Col(0x01D, 1, 0.02, 0, "0.00", "air flow meter [V]"), new Col(0x00D, 1, 1, 0, "0", "manifold pressure [kPa]"), new Col(0x023, 1, 1, 0, "0", "atmospheric pressure [kPa]"),
        new Col(0x046, 1, 1 / 128.0, 0, "0.000", "lambda SSM"), new Col(0x009, 1, 100 / 128.0, -100, "0.0", "fuel correction [%]"), new Col(0x00A, 1, 100 / 128.0, -100, "0.0", "fuel learning [%]"), new Col(0x020, 1, 0.256, 0, "0.00", "injection [ms]"),
        new Col(0x011, 1, 0.5, -64, "0.0", "ignition timing [deg]"), new Col(0x0F9, 1, 1 / 16.0, 0, "0.00", "IAM (1 = no knock)"), new Col(0x028, 1, 0.5, -64, "0.0", "timing advance with learning [deg]"),
        // 0x199: one count is 0.5 degree in this ROM (code 0x28000). Scan tools use 0.25 and show half of the real value.
        new Col(0x199, 1, 0.5, -64, "0.0", "learned knock correction [deg]"),
        new Col(0x03C, 1, 1, -50, "0", "cam angle right [deg]"), new Col(0x03D, 1, 1, -50, "0", "cam angle left [deg]"), new Col(0x03E, 1, 100 / 255.0, 0, "0.0", "cam valve duty right [%]"), new Col(0x03F, 1, 100 / 255.0, 0, "0.0", "cam valve duty left [%]"),
        new Col(0x039, 1, 1, 0, "0", "EGR valve [steps]"), new Col(0x008, 1, 1, -40, "0", "coolant [C]"), new Col(0x012, 1, 1, -40, "0", "intake air [C]"), new Col(0x01C, 1, 0.08, 0, "0.0", "battery [V]"), new Col(0x018, 2, 0.005, 0, "0.000", "rear O2 [V]"),
        // from OBD (mode 01): finer lambda, and the target. The ECU reports a target of exactly 1.0 whenever the lambda control is active,
        // also when it really aims at a rich mixture (code 0x3F468).
        new Col(-0x44, 2, 1 / 32768.0, 0, "0.000", "open loop lambda target (1 = closed loop)"), new Col(-0x24, 2, 1 / 32768.0, 0, "0.000", "lambda"),
    };
    // fallback if the ECU refuses SSM: the same columns from OBD {PID, data bytes, column, scale, offset}
    // No pedal: PID 49 is the raw sensor signal here, not the pedal position. The air flow reads 0.4 % lower than over SSM.
    static readonly double[][] Z = { new[] { 0x0C, 2, 0x00E, 0.25, 0 }, new[] { 0x0D, 1, 0x010, 1.0, 0 }, new[] { 0x10, 2, 0x013, 0.01, 0 }, new[] { 0x0B, 1, 0x00D, 1.0, 0 }, new[] { 0x0E, 1, 0x011, 0.5, -64 },
        new[] { 0x05, 1, 0x008, 1.0, -40 }, new[] { 0x0F, 1, 0x012, 1.0, -40 }, new[] { 0x06, 1, 0x009, 100 / 128.0, -100 }, new[] { 0x07, 1, 0x00A, 100 / 128.0, -100 } };

    // This ROM writes the first answer byte over the mode byte of the request and then checks the mode byte again (code 0x785FC).
    // A request for several values is therefore refused unless the first value is 0. So the logger always asks for a byte that is 0 first.
    // These are fault bytes without any fault code behind them. The first one that really reads 0 is used.
    static readonly int[] ZERO = { 0x123, 0x124, 0x09C, 0x0F4, 0x0F5, 0x0A6, 0x0CD };
    static int FindZero(J2534 j) { foreach (int a in ZERO) { var r = j.AskTwice(new byte[] { 0xA8, 0, 0, (byte)(a >> 8), (byte)a }, 250, 400); if (r != null && r[0] == 0xE8 && r.Length == 2 && r[1] == 0) return a; } return -1; }

    static readonly Dictionary<int, Col> byAddr = K.ToDictionary(k => k.Addr);
    static double V(int addr) { return byAddr[addr].Value; }
    static readonly CultureInfo EN = CultureInfo.InvariantCulture; static volatile bool stop; static readonly ManualResetEvent finished = new ManualResetEvent(false);
    static string folder, ini; static bool sound = true; static string chosen;
    [DllImport("kernel32")] static extern uint SetThreadExecutionState(uint f);
    delegate bool Ctrl(int t); [DllImport("kernel32")] static extern bool SetConsoleCtrlHandler(Ctrl h, bool d); static Ctrl handler;

    static List<string[]> Devices()
    {
        var o = new List<string[]>();
        foreach (var hive in new[] { RegistryHive.LocalMachine, RegistryHive.CurrentUser })
            using (var b = RegistryKey.OpenBaseKey(hive, RegistryView.Registry32)) using (var k = b.OpenSubKey(@"SOFTWARE\PassThruSupport.04.04"))
            {
                if (k == null) continue;
                foreach (var n in k.GetSubKeyNames()) using (var s = k.OpenSubKey(n))
                { var dll = s.GetValue("FunctionLibrary") as string; if (string.IsNullOrEmpty(dll)) continue; dll = Environment.ExpandEnvironmentVariables(dll); o.Add(new[] { (s.GetValue("Name") as string) ?? n, dll, Convert.ToString(s.GetValue("ISO15765")) == "0" ? "no CAN according to its driver" : "" }); }
            }
        return o;
    }
    static void SetIni(string k, string v)
    {
        try { var l = File.Exists(ini) ? File.ReadAllLines(ini).Where(x => !x.StartsWith(k + "=")).ToList() : new List<string>(); l.Add(k + "=" + v); File.WriteAllLines(ini, l.ToArray(), Encoding.UTF8); } catch { }
    }
    static string GetIni(string k) { try { return File.Exists(ini) ? File.ReadAllLines(ini).Where(x => x.StartsWith(k + "=")).Select(x => x.Substring(k.Length + 1).Trim()).FirstOrDefault() : null; } catch { return null; } }

    /// One interface: no question. Several: asks once and remembers. Key C changes the choice.
    static string[] Choose(bool ask)
    {
        for (; ; )
        {
            var u = Devices();
            if (u.Count == 0) { Console.WriteLine("No J2534 driver found. Install the driver of your interface. Checking again every 5 s..."); for (int i = 0; i < 50 && !stop; i++) Thread.Sleep(100); if (stop) return null; continue; }
            var z = u.FirstOrDefault(x => x[0] == chosen); if (!ask && z != null) return z; if (!ask && u.Count == 1) return u[0];
            Console.WriteLine("\nInterfaces on this computer:"); for (int i = 0; i < u.Count; i++) Console.WriteLine("  " + (i + 1) + ". " + u[i][0] + (File.Exists(u[i][1]) ? "" : "  [driver file missing]") + (u[i][2] != "" ? "  [" + u[i][2] + "]" : ""));
            Console.Write("Number and Enter: "); var s = Console.ReadLine(); if (s == null) return u[0]; int n; if (!int.TryParse(s.Trim(), out n) || n < 1 || n > u.Count) continue;
            chosen = u[n - 1][0]; SetIni("device", chosen); Console.WriteLine("Remembered: " + chosen); return u[n - 1];
        }
    }
    static bool Key(char c) { try { while (Console.KeyAvailable) if (char.ToUpperInvariant(Console.ReadKey(true).KeyChar) == c) return true; } catch (InvalidOperationException) { } return false; }

    static bool ReadPids(byte[] r, Dictionary<int, int> len, Action<int, int> set)
    {
        if (r == null || r[0] != 0x41) return false; int p = 1;
        while (p < r.Length) { int id = r[p++], n; if (!len.TryGetValue(id, out n) || p + n > r.Length) return true; set(id, n == 1 ? r[p] : r[p] << 8 | r[p + 1]); p += n; }
        return true;
    }
    static readonly Dictionary<int, int> LEN = new Dictionary<int, int> { { 0x44, 2 }, { 0x24, 4 }, { 0x0C, 2 }, { 0x0D, 1 }, { 0x10, 2 }, { 0x0B, 1 }, { 0x0E, 1 }, { 0x05, 1 }, { 0x0F, 1 }, { 0x06, 1 }, { 0x07, 1 } };

    static string Info(J2534 j)
    {
        var r = j.Ask(new byte[] { 9, 4 }, 1000); string id = r != null && r[0] == 0x49 && r.Length > 3 ? new string(r.Skip(3).Where(b => b > 32 && b < 127).Select(b => (char)b).ToArray()) : "?";
        var d = j.Ask(new byte[] { 3 }, 1000); string codes = "not read";
        if (d != null && d[0] == 0x43 && d.Length >= 2) { var l = new List<string>(); for (int i = 2; i + 1 < d.Length; i += 2) if (d[i] != 0 || d[i + 1] != 0) l.Add("PCBU"[d[i] >> 6].ToString() + ((d[i] & 0x3F) << 8 | d[i + 1]).ToString("X4")); codes = l.Count == 0 ? "none" : string.Join(" ", l); }
        return "ROM " + id + ", fault codes: " + codes;
    }

    /// One session: from connecting until the ignition is switched off. true = the ECU answered.
    static bool Session(string[] u, double limit, out bool change)
    {
        change = false;
        using (var j = new J2534(u[1]))
        {
            if (j.Ask(new byte[] { 1, 0 }, 500) == null) return false;
            string info = Info(j); Console.WriteLine("\nConnected: " + u[0] + ". " + info); if (info.IndexOf("D1624EC3") < 0) Console.WriteLine("WARNING: this is not ROM D1624EC3T (4B44307106), some columns may be wrong.");
            var ssm = K.Where(k => k.Addr >= 0).ToArray(); int zero = FindZero(j); var q = new List<byte> { 0xA8, 0, 0, (byte)(Math.Max(zero, 0) >> 8), (byte)Math.Max(zero, 0) }; foreach (var k in ssm) for (int i = 0; i < k.Bytes; i++) { int a = k.Addr + i; q.Add((byte)(a >> 16)); q.Add((byte)(a >> 8)); q.Add((byte)a); }
            var request = q.ToArray(); int total = ssm.Sum(k => k.Bytes); bool useSsm = zero >= 0; int refused = 0;
            string file = Path.Combine(folder, DateTime.Now.ToString("yyyy-MM-dd_HH-mm-ss") + ".csv"); long n = 0, n0 = 0; double maxIam = 0, fullSince = -1, tScreen = 0, tFlush = 0, tSound = -99, last = 0;
            using (var f = new StreamWriter(file, false, new UTF8Encoding(true)))
            {
                f.WriteLine("time [s],clock," + string.Join(",", K.Select(k => k.Name)) + ",load [g/rev],notes"); Console.WriteLine("Writing to: " + file + "\nYou can drive. To stop: ignition off, or close the window. C = change interface."); File.AppendAllText(Path.Combine(folder, "sessions.txt"), Path.GetFileName(file) + "  " + info + "\r\n");
                var z = Stopwatch.StartNew(); string note = ""; if (!useSsm) { note = "the ECU refuses SSM - OBD only"; Console.WriteLine(note); }
                while (!stop && (limit <= 0 || z.Elapsed.TotalSeconds < limit))
                {
                    bool got = false; foreach (var k in K) k.Value = double.NaN; double t = z.Elapsed.TotalSeconds; var clock = DateTime.Now;
                    if (useSsm)
                    {
                        var r = j.AskTwice(request, 250, 400);
                        if (r != null && r[0] == 0xE8 && r.Length == total + 2) { got = true; refused = 0; int p = 2; foreach (var k in ssm) { int v = r[p++]; if (k.Bytes == 2) v = v << 8 | r[p++]; k.Value = v * k.Scale + k.Offset; } }
                        else if (r != null && ++refused < 5) { zero = FindZero(j); if (zero >= 0) { request[3] = (byte)(zero >> 8); request[4] = (byte)zero; } }
                        else if (r != null) { useSsm = false; note = "the ECU refuses SSM - OBD only from here"; Console.WriteLine("\n" + note); }
                    }
                    if (!useSsm)
                        for (int g = 0; g < Z.Length; g += 6)
                        {
                            var zz = Z.Skip(g).Take(6).ToArray();
                            got |= ReadPids(j.AskTwice(new byte[] { 1 }.Concat(zz.Select(x => (byte)x[0])).ToArray(), 120, 300), LEN, (id, v) => { var x = zz.FirstOrDefault(y => y[0] == id); if (x != null) byAddr[(int)x[2]].Value = v * x[3] + x[4]; });
                        }
                    if (got || !useSsm) got |= ReadPids(j.AskTwice(new byte[] { 1, 0x44, 0x24 }, 120, 300), LEN, (id, v) => { Col k; if (byAddr.TryGetValue(-id, out k)) k.Value = v * k.Scale; });
                    double te = z.Elapsed.TotalSeconds;
                    if (!got) { if (te - last > 3) { Console.WriteLine("\nThe ECU went silent (ignition off?)."); break; } continue; }
                    last = te; double rpm = V(0x00E), maf = V(0x013), pedal = V(0x029), iam = V(0x0F9), l1 = V(-0x24);
                    // warnings: lean after 2 s of full throttle, falling IAM
                    if (pedal > 65 && rpm > 1500) { if (fullSince < 0) fullSince = te; } else fullSince = -1;
                    if (fullSince >= 0 && te - fullSince > 2 && l1 > 0.95) note = Add(note, "LEAN"); if (iam < maxIam) note = Add(note, "IAM DROPPED"); if (!double.IsNaN(iam)) maxIam = iam;
                    var s = new StringBuilder(); s.Append(t.ToString("0.000", EN)).Append(',').Append(clock.ToString("HH:mm:ss.fff", EN));
                    foreach (var k in K) { s.Append(','); if (!double.IsNaN(k.Value)) s.Append(k.Value.ToString(k.Fmt, EN)); }
                    s.Append(','); if (rpm > 300) s.Append((maf * 60 / rpm).ToString("0.000", EN)); s.Append(',').Append(note); f.WriteLine(s.ToString()); n++;
                    if (note != "" && te - tSound > 3) { tSound = te; Console.WriteLine("\n" + t.ToString("0", EN) + " s: " + note); if (sound) ThreadPool.QueueUserWorkItem(_ => { try { Console.Beep(1800, 350); } catch { } }); } note = "";
                    if (te - tFlush > 1) { f.Flush(); tFlush = te; }
                    if (te - tScreen > 0.5) { Console.Write(string.Format(EN, "\r{0,6:0} s | {1:0.0} samples/s | {2,4:0} rpm | {3,5:0.0} g/s | lambda {4:0.00} | IAM {5:0.00} | coolant {6:0}   ", te, (n - n0) / (te - tScreen), rpm, maf, l1, iam, V(0x008))); tScreen = te; n0 = n; if (Key('C')) { change = true; break; } }
                }
            }
            Console.WriteLine("\nSaved " + n + " samples: " + file); return true;
        }
    }
    static string Add(string a, string b) { return a == "" ? b : a.Contains(b) ? a : a + " + " + b; }

    static int Main(string[] a)
    {
        Func<string, string> op = n => { int i = Array.IndexOf(a, n); return i >= 0 && i + 1 < a.Length ? a[i + 1] : null; };
        string here = AppDomain.CurrentDomain.BaseDirectory; ini = Path.Combine(here, "logger.ini"); folder = Path.Combine(here, "logs");
        try { Directory.CreateDirectory(folder); var p = Path.Combine(folder, ".test"); File.WriteAllText(p, ""); File.Delete(p); } catch { folder = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "D1624EC3T logs"); Directory.CreateDirectory(folder); ini = Path.Combine(folder, "logger.ini"); }
        chosen = GetIni("device"); sound = GetIni("sound") != "0"; double limit = 0; if (op("--seconds") != null) limit = double.Parse(op("--seconds"), EN);
        Console.WriteLine("Logger for the Subaru Legacy ECU WA12212970WWW, ROM 4B44307106 (D1624EC3T). It only reads and changes nothing in the ECU.\nDo not run it while flashing a ROM.");
        if (a.Contains("--list")) { foreach (var x in Devices()) Console.WriteLine(x[0] + " | " + x[1]); return 0; }
        handler = t => { stop = true; finished.WaitOne(3000); return true; }; SetConsoleCtrlHandler(handler, true); SetThreadExecutionState(0x80000001);      // keep the laptop awake
        var u = op("--dll") != null ? new[] { "file " + Path.GetFileName(op("--dll")), op("--dll"), "" } : Choose(false); string shown = ""; int code = 1;
        while (!stop && u != null)
        {
            bool change = false; string m = "Waiting for the ECU: switch the ignition on. (C = change interface)";
            try { if (Session(u, limit, out change)) { shown = ""; code = 0; } } catch (LogError e) { m = u[0] + ": " + e.Message + ". Plug the interface in. (C = change interface)"; } catch (IOException e) { m = "Write error: " + e.Message; }
            if (limit > 0 && code == 0) break; if (stop) break;
            if (change || Key('C')) { u = Choose(true); continue; } if (m != shown) { Console.WriteLine(m); shown = m; } for (int i = 0; i < 15 && !stop; i++) Thread.Sleep(100);
        }
        finished.Set(); return code;
    }
}
