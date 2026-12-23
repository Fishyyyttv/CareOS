# hear.ps1 SECONDS: when does this PC's own output carry the 17 kHz test beep? Prints "beep EPOCH LEVEL".
# Only that one tone's strength is worked out, piece by piece; nothing of the sound is kept.
param([int]$Seconds = 40)
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Threading; using System.Diagnostics;
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class DevEnum {}
[ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IEnum { int N1(); [PreserveSig] int GetDefault(int flow, int role, out IDev d); }
[ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IDev { [PreserveSig] int Activate(ref Guid iid, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
[ComImport, Guid("1CB9AD4C-DBFA-4c32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IClient {
 [PreserveSig] int Initialize(int mode, int flags, long buf, long per, IntPtr fmt, IntPtr sess); [PreserveSig] int GetBufferSize(out uint n); [PreserveSig] int GetStreamLatency(out long l); [PreserveSig] int GetPadding(out uint n);
 [PreserveSig] int IsFormat(int m, IntPtr f, out IntPtr c); [PreserveSig] int GetMixFormat(out IntPtr f); [PreserveSig] int GetPeriod(out long a, out long b); [PreserveSig] int Start(); [PreserveSig] int Stop(); [PreserveSig] int Reset(); [PreserveSig] int SetEvent(IntPtr h); [PreserveSig] int GetService(ref Guid iid, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
[ComImport, Guid("C8ADBD64-E71E-48a0-A4DE-185C395CD317"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface ICap { [PreserveSig] int GetBuffer(out IntPtr p, out uint n, out uint fl, out long pos, out long qpc); [PreserveSig] int Release(uint n); [PreserveSig] int Next(out uint n); }
public static class Hear { public static void Run(int secs) {
 IDev d; ((IEnum)new DevEnum()).GetDefault(0, 0, out d); object o; Guid g = typeof(IClient).GUID; d.Activate(ref g, 23, IntPtr.Zero, out o); var c = (IClient)o; IntPtr f; c.GetMixFormat(out f);
 int ch = Marshal.ReadInt16(f, 2), rate = Marshal.ReadInt32(f, 4), bits = Marshal.ReadInt16(f, 14); int hr = c.Initialize(0, 0x20000, 10000000, 0, f, IntPtr.Zero); long lat; c.GetStreamLatency(out lat);
 Console.WriteLine("output " + rate + " Hz " + ch + " channels " + bits + " bits, start " + hr.ToString("x") + ", stream latency " + lat / 1e4 + " ms");
 g = typeof(ICap).GUID; c.GetService(ref g, out o); var cap = (ICap)o; c.Start(); int W = rate / 200; double re = 0, im = 0, floor = 1e-5, most = 0; int k = 0, said = 0; bool on = false; int quiet = 0;
 double epoch = (DateTime.UtcNow - new DateTime(1970, 1, 1)).TotalSeconds - Stopwatch.GetTimestamp() / (double)Stopwatch.Frequency; var sw = Stopwatch.StartNew(); float[] s = new float[0];
 while (sw.Elapsed.TotalSeconds < secs) { uint n; cap.Next(out n); if (n == 0) { Thread.Sleep(3); continue; } IntPtr p; uint fl; long pos, q; cap.GetBuffer(out p, out n, out fl, out pos, out q); if (s.Length < n * ch) s = new float[n * ch]; Marshal.Copy(p, s, 0, (int)n * ch); cap.Release(n);
  for (int i = 0; i < n; i++) { double a = 2 * Math.PI * 17000 * k / rate, v = (fl & 2) != 0 ? 0 : s[i * ch]; re += v * Math.Cos(a); im += v * Math.Sin(a); if (++k == W) { double l = Math.Sqrt(re * re + im * im) / W; re = im = 0; k = 0; most = Math.Max(most, l); floor += (Math.Min(l, floor * 4) - floor) * 0.02;
    if (sw.Elapsed.TotalSeconds > said + 10) { said += 10; Console.WriteLine("strongest " + most.ToString("E1") + " floor " + floor.ToString("E1")); most = 0; }
    if (l > 1e-4 && l > floor * 8) { if (!on && quiet > 60) Console.WriteLine("beep " + (epoch + q / 1e7 + i / (double)rate - 0.005).ToString("F3") + " " + l.ToString("E1")); on = true; quiet = 0; } else { on = false; quiet++; } } } }
 c.Stop(); } }
'@
[Hear]::Run($Seconds)
