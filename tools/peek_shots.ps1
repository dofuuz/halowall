param([string]$Dir, [int]$Seconds = 180, [int]$IntervalMs = 1000)
# Saves a half-resolution screenshot of the primary monitor every IntervalMs (file name: index_elapsed-seconds),
# e.g. to see what windows look like during taskbar Window Peek (M5-1). Run it hidden in the background:
#   Start-Process powershell -ArgumentList '-NoProfile -ExecutionPolicy Bypass -File tools\peek_shots.ps1 -Dir C:\tmp\shots' -WindowStyle Hidden
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force $Dir | Out-Null
$sw = [Diagnostics.Stopwatch]::StartNew(); $i = 0
while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
  $b = New-Object System.Drawing.Bitmap 3840, 2160
  [System.Drawing.Graphics]::FromImage($b).CopyFromScreen(0, 0, 0, 0, $b.Size)
  $s = New-Object System.Drawing.Bitmap $b, 1920, 1080
  $s.Save((Join-Path $Dir ('shot_{0:D3}_{1}.png' -f $i, [int]$sw.Elapsed.TotalSeconds)))
  $s.Dispose(); $b.Dispose(); $i++
  Start-Sleep -Milliseconds $IntervalMs
}
