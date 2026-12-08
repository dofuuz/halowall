# CI: shows two colored test windows, runs HaloWall and saves a screenshot of the primary screen, so how the glow looks
# on the runner's Windows (Server 2022, the Windows 10 code base, classic wallpaper attach) can be checked by eye.
param([string]$Exe = 'build/Release/halowall.exe', [string]$Out = 'build/screenshot.png')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

# On the runner its agent's console covers part of the desktop: minimize everything first (never on a dev PC).
if ($env:GITHUB_ACTIONS) { (New-Object -ComObject Shell.Application).MinimizeAll(); Start-Sleep 1 }

$area = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea
$windows = foreach ($w in @(@{ x = 0.15; color = [Drawing.Color]::FromArgb(230, 60, 40) },
                            @{ x = 0.55; color = [Drawing.Color]::FromArgb(40, 120, 230) })) {
    $f = New-Object Windows.Forms.Form
    $f.Text = 'HaloWall CI'
    $f.StartPosition = 'Manual'
    $f.BackColor = $w.color
    $f.Bounds = New-Object Drawing.Rectangle ([int]($area.X + $area.Width * $w.x)), ([int]($area.Y + $area.Height * 0.3)),
                                              ([int]($area.Width * 0.3)), ([int]($area.Height * 0.4))
    $f.Show()
    $f
}
[Windows.Forms.Application]::DoEvents()

$log = Join-Path (Get-Location) 'build/screenshot.log'
$p = Start-Process $Exe "--log `"$log`" --seconds 8" -PassThru
try {
    $until = (Get-Date).AddSeconds(5)  # attach, first frames and the fade-in
    while ((Get-Date) -lt $until) { [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 50 }
    $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object Drawing.Bitmap $b.Width, $b.Height
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.Location, [Drawing.Point]::Empty, $b.Size)
    $bmp.Save((Join-Path (Get-Location) $Out), [Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
} finally {
    if (-not $p.HasExited) { Stop-Process $p.Id -Force }
    foreach ($f in $windows) { $f.Close() }
}
Write-Output "saved $Out ($($b.Width)x$($b.Height))"
Get-Content $log
