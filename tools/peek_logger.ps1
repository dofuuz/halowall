param([string]$Out, [int]$Seconds = 180)
# Usage (M5-1): run in the background while reproducing Window Peek; compare with the app's --log.
#   powershell -File tools/peek_logger.ps1 -Out C:/tmp/peek_windows.log -Seconds 240
# Logs changes of top-level windows (appear/disappear, cloak, ex-style, layered alpha, visibility, rect) every 100 ms.
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class PeekLog {
  delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll")] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr GetWindowLongPtr(IntPtr h, int i);
  [DllImport("user32.dll")] static extern bool GetLayeredWindowAttributes(IntPtr h, out uint key, out byte alpha, out uint flags);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [StructLayout(LayoutKind.Sequential)] struct RECT { public int L, T, R, B; }
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int s);
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int s);

  static string Describe(IntPtr h) {
    var c = new StringBuilder(128); GetClassName(h, c, 128);
    var t = new StringBuilder(64); GetWindowText(h, t, 64);
    bool vis = IsWindowVisible(h);
    long ex = (long)GetWindowLongPtr(h, -20);
    int cloak; DwmGetWindowAttribute(h, 14, out cloak, 4);
    RECT r; DwmGetWindowAttribute(h, 9, out r, 16);
    uint key, flags; byte alpha = 255;
    string lay = "";
    if ((ex & 0x80000) != 0 && GetLayeredWindowAttributes(h, out key, out alpha, out flags)) lay = " layeredAlpha=" + alpha + " flags=" + flags;
    return string.Format("vis={0} cloak={1} ex=0x{2:X} rect={3},{4},{5},{6}{7} class={8} title=\"{9}\"",
      vis ? 1 : 0, cloak, ex, r.L, r.T, r.R, r.B, lay, c, t);
  }

  public static void Run(string outPath, int seconds) {
    SetThreadDpiAwarenessContext((IntPtr)(-4));
    var prev = new Dictionary<IntPtr, string>();
    var sw = System.Diagnostics.Stopwatch.StartNew();
    using (var w = new System.IO.StreamWriter(outPath)) {
      while (sw.Elapsed.TotalSeconds < seconds) {
        var cur = new Dictionary<IntPtr, string>();
        EnumWindows((h, l) => {
          if (IsWindowVisible(h)) cur[h] = Describe(h);
          return true;
        }, IntPtr.Zero);
        string ts = sw.Elapsed.TotalSeconds.ToString("F1");
        foreach (var kv in cur) {
          string old;
          if (!prev.TryGetValue(kv.Key, out old)) w.WriteLine(ts + " + " + kv.Key.ToString("X") + " " + kv.Value);
          else if (old != kv.Value) w.WriteLine(ts + " ~ " + kv.Key.ToString("X") + " " + kv.Value);
        }
        foreach (var kv in prev) if (!cur.ContainsKey(kv.Key)) w.WriteLine(ts + " - " + kv.Key.ToString("X") + " " + kv.Value);
        w.Flush();
        prev = cur;
        System.Threading.Thread.Sleep(100);
      }
    }
  }
}
"@
[PeekLog]::Run($Out, $Seconds)
