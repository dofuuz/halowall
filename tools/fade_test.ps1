param([int]$X0 = 4400, [int]$Y0 = 60, [int]$W = 400, [int]$H = 200)
# Usage: run while HaloWall is running. Minimizes and restores a test window and prints the glow luma next to it
# every ~30 ms, to see the fade-out/fade-in (fade_ms). X0/Y0 = screen px of a free desktop area.
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public static class U5 {
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
}
"@
[U5]::SetThreadDpiAwarenessContext([IntPtr](-4)) | Out-Null
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$f = New-Object System.Windows.Forms.Form
$f.FormBorderStyle = 'None'; $f.StartPosition = 'Manual'; $f.BackColor = [System.Drawing.Color]::FromArgb(255, 140, 20)
$f.Show()
[U5]::SetWindowPos($f.Handle, [IntPtr]::Zero, $X0, $Y0, $W, $H, 0x40) | Out-Null
[System.Windows.Forms.Application]::DoEvents()
Start-Sleep -Milliseconds 1200
$probe = New-Object System.Drawing.Bitmap 5, 5
$gp = [System.Drawing.Graphics]::FromImage($probe)
function Luma {
  $gp.CopyFromScreen($X0 + $W + 30, $Y0 + $H / 2, 0, 0, $probe.Size)
  $c = $probe.GetPixel(2, 2); return [math]::Round(0.2126 * $c.R + 0.7152 * $c.G + 0.0722 * $c.B)
}
function Series($label, $Ms = 450) {
  $sw = [System.Diagnostics.Stopwatch]::StartNew(); $out = @()
  while ($sw.ElapsedMilliseconds -lt $Ms) { [System.Windows.Forms.Application]::DoEvents(); $out += "{0}:{1}" -f $sw.ElapsedMilliseconds, (Luma); Start-Sleep -Milliseconds 25 }
  "$label " + ($out -join ' ')
}
"before: " + (Luma)
[U5]::ShowWindow($f.Handle, 6) | Out-Null   # minimize
Series "minimize"
Start-Sleep -Milliseconds 800
[U5]::ShowWindow($f.Handle, 9) | Out-Null   # restore
Series "restore " 1500
$f.Close()
