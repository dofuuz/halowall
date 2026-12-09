# Runs in the test PC's logged-in desktop session (started by bench.py through a scheduled task): shows test windows
# and measures them without HaloWall, with it, and with it logging GPU times. Touches no other app's windows.
param(
    [double]$Seconds = 6,
    [string]$Set = '',            # settings for the run: "frame_rate=30;spread=100" (default settings otherwise)
    [string]$Scenes = 'idle,drag,color,center',
    [string]$Variants = 'off,on,log'
)
$ErrorActionPreference = 'Stop'
$dir = $PSScriptRoot
$out = "$dir\out"
$ini = "$env:APPDATA\HaloWall\config.ini"
$iniBackup = "$env:APPDATA\HaloWall\config.ini.bench-backup"
$iniNone = "$iniBackup.none"
$exe = "$dir\halowall.exe"

Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public static class Native {
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] static extern IntPtr OpenInputDesktop(uint f, bool inherit, uint access);
    [DllImport("user32.dll")] static extern bool CloseDesktop(IntPtr d);
    [DllImport("user32.dll")] static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
    [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint s);
    [DllImport("dwmapi.dll")] public static extern int DwmFlush();
    public static bool DesktopUnlocked() {  // fails on the lock screen's secure desktop
        IntPtr d = OpenInputDesktop(0, false, 0x1FF);
        if (d == IntPtr.Zero) return false;
        CloseDesktop(d);
        return true;
    }
    public static void Wake() {
        SetThreadExecutionState(0x80000003);  // continuous: system and display required
        mouse_event(1, 1, 0, 0, UIntPtr.Zero);
        mouse_event(1, -1, 0, 0, UIntPtr.Zero);
    }
    public static void AllowSleep() { SetThreadExecutionState(0x80000000); }
    public static double QpcMs() { return Stopwatch.GetTimestamp() * 1000.0 / Stopwatch.Frequency; }
}

public class TestWindow : Form {
    public Color Body;
    public Rectangle Box;     // a box in the middle that changes in the "center" scene
    public Color BoxColor = Color.Black;
    public Rectangle Caret;   // a text caret that blinks in the "caret" scene
    public bool CaretOn;
    public TestWindow(string title, Rectangle r, Color c) {
        Text = title; Body = c; StartPosition = FormStartPosition.Manual; Bounds = r; TopMost = true;
        DoubleBuffered = true;
        Box = new Rectangle(ClientSize.Width * 3 / 8, ClientSize.Height * 3 / 8, ClientSize.Width / 4, ClientSize.Height / 4);
        Caret = new Rectangle(ClientSize.Width / 8, ClientSize.Height / 8, DeviceDpi * 2 / 96, DeviceDpi * 20 / 96);
    }
    protected override bool ShowWithoutActivation { get { return true; } }
    protected override void OnPaintBackground(PaintEventArgs e) {}
    protected override void OnPaint(PaintEventArgs e) {
        using (var b = new SolidBrush(Body)) e.Graphics.FillRectangle(b, e.ClipRectangle);
        using (var b = new SolidBrush(BoxColor)) e.Graphics.FillRectangle(b, Box);
        if (CaretOn) e.Graphics.FillRectangle(Brushes.Black, Caret);
    }
}

public static class Scene {
    static List<TestWindow> wins = new List<TestWindow>();
    static Rectangle area;
    static Rectangle home;
    public static void Open() {
        area = Screen.PrimaryScreen.WorkingArea;
        Color[] c = { Color.FromArgb(230, 60, 40), Color.FromArgb(40, 120, 230), Color.FromArgb(60, 200, 90), Color.FromArgb(235, 200, 60) };
        for (int i = 0; i < 4; ++i) {
            var r = new Rectangle(area.X + area.Width * (i % 2 == 0 ? 8 : 58) / 100, area.Y + area.Height * (i < 2 ? 8 : 56) / 100,
                                  area.Width * 34 / 100, area.Height * 34 / 100);
            var w = new TestWindow("HaloWall bench " + i, r, c[i]);
            w.Show();
            wins.Add(w);
        }
        home = wins[0].Bounds;
        Application.DoEvents();
    }
    public static void Close() {
        foreach (var w in wins) w.Close();
        wins.Clear();
        Application.DoEvents();
    }
    static Color Hue(double t) {
        return Color.FromArgb((int)(128 + 100 * Math.Sin(t)), (int)(128 + 100 * Math.Sin(t + 2.1)), (int)(128 + 100 * Math.Sin(t + 4.2)));
    }
    // Plays a scene; one step per DWM frame. Returns steps per second (what the animation really reached).
    public static double Play(string name, double seconds) {
        var sw = Stopwatch.StartNew();
        int steps = 0;
        var a = wins[0];
        while (sw.Elapsed.TotalSeconds < seconds) {
            double t = sw.Elapsed.TotalSeconds;
            if (name == "drag")
                a.Location = new Point(home.X + (int)(area.Width * 0.12 * (1 - Math.Cos(t * 2))), home.Y + (int)(area.Height * 0.10 * Math.Sin(t * 2)));
            else if (name == "color") { a.Body = Hue(t * 3); a.Invalidate(); a.Update(); }
            else if (name == "center") { a.BoxColor = Hue(t * 3); a.Invalidate(a.Box); a.Update(); }
            else if (name == "caret") {  // blinks like a text caret (530 ms), nothing drawn in between
                bool on = ((int)(t * 1000) / 530) % 2 == 0;
                if (on != a.CaretOn) { a.CaretOn = on; a.Invalidate(a.Caret); a.Update(); }
            }
            else if (name != "idle") throw new ArgumentException("unknown scene " + name);
            Application.DoEvents();
            // In "idle" and "caret" a timer-driven step must not keep DWM awake: DwmFlush would just wait.
            if (name == "idle" || name == "caret") System.Threading.Thread.Sleep(name == "idle" ? 50 : 10);
            else Native.DwmFlush();
            ++steps;
        }
        // Same start for every measurement.
        a.Location = home.Location; a.Body = Color.FromArgb(230, 60, 40); a.BoxColor = Color.Black; a.CaretOn = false;
        a.Invalidate();
        Application.DoEvents();
        return steps / sw.Elapsed.TotalSeconds;
    }
    public static void Shot(string path) {
        var b = Screen.PrimaryScreen.Bounds;
        using (var bmp = new Bitmap(b.Width, b.Height)) {
            using (var g = Graphics.FromImage(bmp)) g.CopyFromScreen(b.Location, Point.Empty, b.Size);
            bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
        }
    }
}
'@

# Per-process running time of the GPU 3D engines (100 ns). WMI class names don't depend on the display language.
function Get-Gpu {
    $r = @{}
    foreach ($i in @(Get-CimInstance Win32_PerfRawData_GPUPerformanceCounters_GPUEngine)) {
        if ($i.Name -match '^pid_(\d+)_luid_(\w+?_\w+?)_phys_(\d+)_eng_(\d+)_engtype_(3D|Compute)') {
            $r[$i.Name] = @{ pid = [int]$Matches[1]; engine = "$($Matches[2])_$($Matches[4])_$($Matches[5])"
                             t = [double]$i.Timestamp_Sys100NS; v = [double]$i.RunningTime }
        }
    }
    $r
}

function Stop-HaloWall { Get-Process halowall -ErrorAction SilentlyContinue | Stop-Process -Force; Start-Sleep -Milliseconds 500 }

function Restore-Config {
    if (Test-Path $iniBackup) { Move-Item $iniBackup $ini -Force }
    elseif (Test-Path $iniNone) { Remove-Item $ini, $iniNone -Force -ErrorAction SilentlyContinue }
}

function Write-Result($r) {
    [IO.File]::WriteAllText("$out\result.json", ($r | ConvertTo-Json -Depth 6))  # UTF-8 without BOM
}

if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory $out | Out-Null
$result = @{ ok = $false; error = ''; env = @{}; runs = @(); qpcFrequency = [Diagnostics.Stopwatch]::Frequency }
$userExe = $null
try {
    [void][Native]::SetProcessDpiAwarenessContext([IntPtr]-4)
    [Native]::Wake()
    Start-Sleep 3  # the display may have been off
    if (-not [Native]::DesktopUnlocked()) { throw 'the desktop is locked: log in on the test PC' }

    $gpu = Get-CimInstance Win32_VideoController
    $screens = [Windows.Forms.Screen]::AllScreens
    $result.env = @{
        gpu = @($gpu | ForEach-Object { "$($_.Name) ($($_.DriverVersion)) $($_.CurrentRefreshRate) Hz" })
        cpu = (@(Get-CimInstance Win32_Processor)[0]).Name
        os = (Get-CimInstance Win32_OperatingSystem).Version
        screens = @($screens | ForEach-Object { "$($_.Bounds.Width)x$($_.Bounds.Height)" })
        memory = @(Get-CimInstance Win32_PhysicalMemory | ForEach-Object { "$([math]::Round($_.Capacity/1GB)) GB type $($_.SMBIOSMemoryType) $($_.ConfiguredClockSpeed) MT/s" })
        exe = (Get-FileHash $exe).Hash
        settings = $Set
    }

    $running = @(Get-Process halowall -ErrorAction SilentlyContinue)
    if ($running) { $userExe = $running[0].Path }
    Stop-HaloWall
    New-Item -ItemType Directory -Force (Split-Path $ini) | Out-Null
    if (-not (Test-Path $iniBackup) -and -not (Test-Path $iniNone)) {  # else: left over by a run that died
        if (Test-Path $ini) { Move-Item $ini $iniBackup } else { New-Item $iniNone -ItemType File | Out-Null }
    }
    $text = "[glow]`r`n" + (($Set -split ';' | Where-Object { $_ }) -join "`r`n") + "`r`n"
    [IO.File]::WriteAllText($ini, $text, [Text.Encoding]::Unicode)

    [Scene]::Open()
    foreach ($variant in $Variants -split ',') {
        Stop-HaloWall
        $proc = $null
        if ($variant -eq 'on') { $proc = Start-Process $exe -ArgumentList '--seconds 600' -PassThru }
        if ($variant -eq 'log') { $proc = Start-Process $exe -ArgumentList "--log `"$out\halowall.log`" --seconds 600" -PassThru }
        Start-Sleep 4
        foreach ($scene in $Scenes -split ',') {
            [Native]::Wake()
            [void][Scene]::Play($scene, 1)
            if ($proc -and $proc.HasExited) { throw "halowall exited ($variant, $scene)" }
            $g0 = Get-Gpu
            $cpu0 = if ($proc) { $proc.Refresh(); $proc.TotalProcessorTime.TotalSeconds } else { 0 }
            $q0 = [Native]::QpcMs()
            $fps = [Scene]::Play($scene, $Seconds)
            $q1 = [Native]::QpcMs()
            $cpu1 = if ($proc) { $proc.Refresh(); $proc.TotalProcessorTime.TotalSeconds } else { 0 }
            $g1 = Get-Gpu
            if ($proc -and $proc.HasExited) { throw "halowall exited ($variant, $scene)" }
            if (-not [Native]::DesktopUnlocked()) { throw 'the desktop got locked during the test' }
            $engines = @{}; $mine = 0.0; $dwm = 0.0
            $dwmIds = @(Get-Process dwm -ErrorAction SilentlyContinue | ForEach-Object Id)
            foreach ($k in $g1.Keys) {
                $b = $g1[$k]
                $a = $g0[$k]
                if (-not $a) { continue }
                $pct = 100 * ($b.v - $a.v) / ($b.t - $a.t)
                $engines[$b.engine] = [double]$engines[$b.engine] + $pct
                if ($proc -and $b.pid -eq $proc.Id) { $mine += $pct }
                if ($dwmIds -contains $b.pid) { $dwm += $pct }
            }
            $busiest = ($engines.Values | Measure-Object -Maximum).Maximum
            $result.runs += @{ variant = $variant; scene = $scene; qpcStartMs = $q0; qpcEndMs = $q1; sceneFps = $fps
                               gpuTotal = $busiest; gpuHaloWall = $mine; gpuDwm = $dwm
                               cpuHaloWall = 100 * ($cpu1 - $cpu0) / (($q1 - $q0) / 1000) }
            if ($variant -eq 'on') { [Scene]::Shot("$out\$scene.png") }
            Write-Result $result
        }
    }
    $result.ok = $true
} catch {
    $result.error = "$_ (line $($_.InvocationInfo.ScriptLineNumber))"
} finally {
    Stop-HaloWall
    [Scene]::Close()
    Restore-Config
    [Native]::AllowSleep()
    if ($userExe) { Start-Process $userExe }
    Write-Result $result
    New-Item "$out\done" -ItemType File -Force | Out-Null
}
