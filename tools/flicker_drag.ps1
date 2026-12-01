param([string]$Out, [int]$W = 300, [int]$H = 150, [string]$Pattern = 'solid', [int]$Speed = 12, [int]$Frames = 75, [int]$X0 = 4400, [int]$Y0 = 30, [switch]$Vertical, [string]$Image = '', [int]$SubSteps = 1)
# Usage: run while ambi-lightin is running; X0/Y0 = screen px of a free desktop area (defaults: a secondary monitor at x=3840).
# Moves a test window at constant speed (px per ~16 ms) and samples the glow at window-relative points while moving.
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public static class U2 {
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
}
"@
[U2]::SetThreadDpiAwarenessContext([IntPtr](-4)) | Out-Null
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

$x0 = $X0; $y0 = $Y0
$f = New-Object System.Windows.Forms.Form
$f.FormBorderStyle = 'None'; $f.StartPosition = 'Manual'; $f.TopMost = $true; $f.Text = 'flicker-drag'
$img = New-Object System.Drawing.Bitmap $W, $H
$gi = [System.Drawing.Graphics]::FromImage($img)
if ($Pattern -eq 'solid') { $gi.Clear([System.Drawing.Color]::FromArgb(255, 140, 20)) }
elseif ($Pattern -eq 'image') { $gi.DrawImage([System.Drawing.Image]::FromFile($Image), 0, 0, $W, $H) }
elseif ($Pattern -eq 'lines2') {
  # black window with two thin white lines near the top, like a dark editor with two rows of text
  $gi.Clear([System.Drawing.Color]::Black)
  foreach ($ly in 40, 58) { $gi.FillRectangle([System.Drawing.Brushes]::White, 20, $ly, $W - 40, 2) }
}
else {
  $cols = @([System.Drawing.Color]::FromArgb(230,30,30), [System.Drawing.Color]::FromArgb(30,60,230),
            [System.Drawing.Color]::FromArgb(30,200,60), [System.Drawing.Color]::FromArgb(240,220,30))
  for ($x = 0; $x -lt $W; $x += 20) { $gi.FillRectangle((New-Object System.Drawing.SolidBrush $cols[($x / 20) % 4]), $x, 0, 20, $H) }
}
$f.BackgroundImage = $img
$f.Show()
[U2]::SetWindowPos($f.Handle, [IntPtr](-1), $x0, $y0, $W, $H, 0x40) | Out-Null
[System.Windows.Forms.Application]::DoEvents()
Start-Sleep -Milliseconds 800

$probe = New-Object System.Drawing.Bitmap 7, 7
$gp = [System.Drawing.Graphics]::FromImage($probe)
function Luma([int]$px, [int]$py) {
  $gp.CopyFromScreen($px - 3, $py - 3, 0, 0, $probe.Size)
  $s = 0.0
  for ($i = 0; $i -lt 7; $i++) { for ($j = 0; $j -lt 7; $j++) { $c = $probe.GetPixel($i, $j); $s += 0.2126*$c.R + 0.7152*$c.G + 0.0722*$c.B } }
  return $s / 49
}
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$series = @{ below = @(); right = @() }
for ($k = 0; $k -lt $Frames; $k++) {
  # SubSteps > 1: split each frame's motion into smaller moves spread over the frame, like a mouse drag
  # (the window position then keeps changing between the frame DWM composes and the moment we query it)
  for ($j = 1; $j -le $SubSteps; $j++) {
    while ($sw.Elapsed.TotalMilliseconds -lt ($k + ($j - 1) / $SubSteps) * 16.7) { }
    $d = [int][math]::Round(($k - 1 + $j / $SubSteps) * $Speed)
    $x = $x0; $y = $y0
    if ($Vertical) { $y = $y0 + $d } else { $x = $x0 + $d }
    [U2]::SetWindowPos($f.Handle, [IntPtr](-1), $x, $y, $W, $H, 0x50) | Out-Null
  }
  [System.Windows.Forms.Application]::DoEvents()
  if ($k -ge 15) {  # skip the start: the glow is still catching up with the motion
    $series.below += Luma ($x + $W / 2) ($y + $H + 30)
    $series.right += Luma ($x + $W + 40) ($y + $H / 2)
  }
}
$f.Close()
$lines = for ($i = 0; $i -lt $series.below.Count; $i++) { "{0},{1}" -f $series.below[$i], $series.right[$i] }
@("below,right") + $lines | Set-Content $Out
foreach ($name in 'below', 'right') {
  $v = $series[$name]
  $m = ($v | Measure-Object -Average -Minimum -Maximum)
  $d = for ($i = 1; $i -lt $v.Count; $i++) { [math]::Abs($v[$i] - $v[$i-1]) }
  $md = ($d | Measure-Object -Average -Maximum)
  "{0} {1,-5}: luma mean {2:N1} min {3:N1} max {4:N1} | frame-to-frame change avg {5:N2} max {6:N2}" -f $Pattern, $name, $m.Average, $m.Minimum, $m.Maximum, $md.Average, $md.Maximum
}
