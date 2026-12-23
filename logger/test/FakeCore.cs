// Fake J2534 interface for the tests: ISO 15765 requests go to the emulator (diagserver) over TCP.
// Like a real interface it adds the echo of the sent message and a start-of-frame mark, to test that the logger skips them.
using System; using System.Collections.Generic; using System.IO; using System.Net.Sockets; using System.Runtime.InteropServices;
public static class FakeCore
{
    static TcpClient c; static NetworkStream s; static readonly Queue<byte[]> q = new Queue<byte[]>(); static readonly Queue<int> st = new Queue<int>(); static bool filterSet;
    static int Port { get { return int.Parse(Environment.GetEnvironmentVariable("FAKE_J2534_PORT") ?? "3500"); } }
    public static int Open(IntPtr n, IntPtr d) { try { c = new TcpClient("127.0.0.1", Port); c.NoDelay = true; s = c.GetStream(); } catch { return 8; } Marshal.WriteInt32(d, 7); return 0; }
    public static int Close(int d) { if (c != null) c.Close(); c = null; return 0; }
    public static int Connect(int d, int p, int f, int b, IntPtr ch) { if (d != 7 || p != 6 || b != 500000) return 5; Marshal.WriteInt32(ch, 9); return 0; }
    public static int Disconnect(int ch) { return 0; }
    static int I(IntPtr m, int o) { return Marshal.ReadInt32(m, o); }
    static uint Id(IntPtr m) { uint v = 0; for (int i = 0; i < 4; i++) v = v << 8 | Marshal.ReadByte(m, 24 + i); return v; }
    public static int Filter(int ch, int t, IntPtr m, IntPtr p, IntPtr f, IntPtr id)
    { if (ch != 9 || t != 3 || I(m, 0) != 6 || I(m, 16) != 4 || Id(m) != 0xFFFFFFFF || Id(p) != 0x7E8 || Id(f) != 0x7E0 || I(f, 8) != 0x40) return 0x16; filterSet = true; Marshal.WriteInt32(id, 1); return 0; }
    public static int Write(int ch, IntPtr m, IntPtr n, int t)
    {
        if (ch != 9 || !filterSet || I(m, 0) != 6 || I(m, 8) != 0x40 || I(n, 0) != 1 || Id(m) != 0x7E0) return 4; int len = I(m, 16) - 4; if (len < 1 || len > 4095) return 0x0A;
        var d = new byte[len]; Marshal.Copy(IntPtr.Add(m, 28), d, 0, len);
        try
        {
            if (d[0] == 0xA8 && Environment.GetEnvironmentVariable("FAKE_NO_SSM") == "1") { q.Enqueue(new byte[] { 0x7F, 0xA8, 0x12 }); st.Enqueue(0); return 0; }
            s.Write(new[] { (byte)(len >> 8), (byte)len }, 0, 2); s.Write(d, 0, len); var h = ReadBytes(2); int r = h[0] << 8 | h[1];
            q.Enqueue(d); st.Enqueue(1); if (r > 7) { q.Enqueue(new byte[0]); st.Enqueue(2); } if (r > 0) { q.Enqueue(ReadBytes(r)); st.Enqueue(0); }
        }
        catch (IOException) { return 8; }
        return 0;
    }
    static byte[] ReadBytes(int n) { var b = new byte[n]; for (int i = 0; i < n;) { int k = s.Read(b, i, n - i); if (k <= 0) throw new IOException(); i += k; } return b; }
    public static int Read(int ch, IntPtr m, IntPtr n, int t)
    {
        if (q.Count == 0) { System.Threading.Thread.Sleep(Math.Min(t, 20)); Marshal.WriteInt32(n, 0); return 0x10; }
        var d = q.Dequeue(); int x = st.Dequeue(); Marshal.WriteInt32(m, 0, 6); Marshal.WriteInt32(m, 4, x); Marshal.WriteInt32(m, 16, 4 + d.Length); uint id = x == 1 ? 0x7E0u : 0x7E8u;
        for (int i = 0; i < 4; i++) Marshal.WriteByte(m, 24 + i, (byte)(id >> 24 - 8 * i)); Marshal.Copy(d, 0, IntPtr.Add(m, 28), d.Length); Marshal.WriteInt32(n, 1); return 0;
    }
    public static int Ioctl(int ch, int id, IntPtr i, IntPtr o) { if (id == 8) { q.Clear(); st.Clear(); } return 0; }
    public static int LastError(IntPtr b) { var t = System.Text.Encoding.ASCII.GetBytes("emulator is not running\0"); Marshal.Copy(t, 0, b, t.Length); return 0; }
}
