param([string]$Out, [int]$W = 300, [int]$H = 150, [string]$Pattern = 'solid', [int]$Steps = 64, [int]$StepPx = 1, [int]$X0 = 4540, [int]$Y0 = 30, [string]$Image = '', [switch]$Vertical)
# Usage: run while ambi-lightin is running; X0/Y0 = screen px of a free desktop area (defaults: a secondary monitor at x=3840).
# Moves a borderless test window across the secondary monitor and samples the glow at fixed window-relative points.
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public static class U {
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
}
"@
[U]::SetThreadDpiAwarenessContext([IntPtr](-4)) | Out-Null
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

$x0 = $X0; $y0 = $Y0
$f = New-Object System.Windows.Forms.Form
$f.FormBorderStyle = 'None'; $f.StartPosition = 'Manual'; $f.TopMost = $true; $f.Text = 'flicker-test'
$img = New-Object System.Drawing.Bitmap $W, $H
$gi = [System.Drawing.Graphics]::FromImage($img)
if ($Pattern -eq 'image') {
  $src = [System.Drawing.Image]::FromFile($Image); $gi.DrawImage($src, 0, 0, $W, $H)
} elseif ($Pattern -eq 'hlines') {
  # thin white lines on black, like dark-mode text rows
  $gi.Clear([System.Drawing.Color]::Black)
  for ($y = 6; $y -lt $H; $y += 9) { $gi.FillRectangle([System.Drawing.Brushes]::White, 0, $y, $W, 1) }
} elseif ($Pattern -eq 'solid') {
  $gi.Clear([System.Drawing.Color]::FromArgb(255, 140, 20))
} else {
  $cols = @([System.Drawing.Color]::FromArgb(230,30,30), [System.Drawing.Color]::FromArgb(30,60,230),
            [System.Drawing.Color]::FromArgb(30,200,60), [System.Drawing.Color]::FromArgb(240,220,30))
  for ($x = 0; $x -lt $W; $x += 20) { $gi.FillRectangle((New-Object System.Drawing.SolidBrush $cols[($x / 20) % 4]), $x, 0, 20, $H) }
}
$f.BackgroundImage = $img
$f.Show()
[U]::SetWindowPos($f.Handle, [IntPtr](-1), $x0, $y0, $W, $H, 0x40) | Out-Null
[System.Windows.Forms.Application]::DoEvents()
Start-Sleep -Milliseconds 800

$probe = New-Object System.Drawing.Bitmap 7, 7
$gp = [System.Drawing.Graphics]::FromImage($probe)
function Luma([int]$px, [int]$py) {
  $gp.CopyFromScreen($px - 3, $py - 3, 0, 0, $probe.Size)
  $s = 0.0
  for ($i = 0; $i -lt 7; $i++) { for ($j = 0; $j -lt 7; $j++) { $c = $probe.GetPixel($i, $j); $s += 0.2126*$c.R + 0.7152*$c.G + 0.0722*$c.B } }
  return [math]::Round($s / 49, 2)
}
$points = @(
  @{n='bot16';  dx={param($x) $x + $W/2}; dy={param($y) $y + $H + 16}},
  @{n='bot40';  dx={param($x) $x + $W/2}; dy={param($y) $y + $H + 40}},
  @{n='right16';dx={param($x) $x + $W + 16}; dy={param($y) $y + $H/2}},
  @{n='right40';dx={param($x) $x + $W + 40}; dy={param($y) $y + $H/2}},
  @{n='right100';dx={param($x) $x + $W + 100}; dy={param($y) $y + $H/2}}
)
$rows = @("step," + (($points | ForEach-Object { $_.n }) -join ','))
for ($s = 0; $s -le $Steps; $s++) {
  $x = $x0; $y = $y0
  if ($Vertical) { $y = $y0 + $s * $StepPx } else { $x = $x0 + $s * $StepPx }
  [U]::SetWindowPos($f.Handle, [IntPtr](-1), $x, $y, $W, $H, 0x50) | Out-Null
  [System.Windows.Forms.Application]::DoEvents()
  Start-Sleep -Milliseconds 120
  $vals = $points | ForEach-Object { Luma (& $_.dx $x) (& $_.dy $y) }
  $rows += "$s," + ($vals -join ',')
}
$f.Close()
$rows | Set-Content -Encoding utf8 $Out
# summary: range (max-min) and std per point
$data = $rows | Select-Object -Skip 1 | ForEach-Object { ,($_.Split(',') | Select-Object -Skip 1 | ForEach-Object { [double]$_ }) }
for ($k = 0; $k -lt $points.Count; $k++) {
  $v = $data | ForEach-Object { $_[$k] }
  $m = ($v | Measure-Object -Average -Minimum -Maximum)
  $sd = [math]::Sqrt(($v | ForEach-Object { ($_ - $m.Average) * ($_ - $m.Average) } | Measure-Object -Sum).Sum / $v.Count)
  "{0,-9} mean {1,6:N1}  min {2,6:N1}  max {3,6:N1}  range {4,5:N1}  std {5,4:N2}" -f $points[$k].n, $m.Average, $m.Minimum, $m.Maximum, ($m.Maximum - $m.Minimum), $sd
}
