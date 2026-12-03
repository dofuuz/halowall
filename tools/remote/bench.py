"""Deploys HaloWall to a test PC over SSH, runs tools/remote/agent.ps1 on its desktop and collects the results.

Usage: python tools/remote/bench.py check | run [--exe PATH] [--name NAME] [--set "fps=30"] [--scenes drag,color]
       python tools/remote/bench.py report RESULT_DIR [RESULT_DIR]

Connection: tools/remote/local/ssh_config with a Host named "target" (local/ is not committed;
setup_target.ps1 prepares the test PC). PresentMon (optional, needs an administrator account on the test PC):
tools/remote/local/PresentMon.exe. Results: tools/remote/local/results/<time>-<name>/.
"""
import argparse
import base64
import csv
import datetime
import json
import pathlib
import re
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
LOCAL = HERE / "local"
SSH_CONFIG = LOCAL / "ssh_config"
REMOTE = "halowall-bench"  # in the remote user's home folder


def powershell(script: str) -> list[str]:
    script = "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'; " + script + "; exit 0"  # errors stop before
    encoded = base64.b64encode(script.encode("utf-16-le")).decode("ascii")
    return ["ssh", "-F", str(SSH_CONFIG), "target", f"powershell -NoProfile -NonInteractive -EncodedCommand {encoded}"]


def remote(script: str, check: bool = True) -> str:
    r = subprocess.run(powershell(script), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90)
    if check and r.returncode:
        sys.exit(f"remote command failed ({r.returncode}):\n{r.stderr or r.stdout}")
    return r.stdout.strip()


def scp(*args: str) -> None:
    subprocess.run(["scp", "-q", "-r", "-F", str(SSH_CONFIG), *args], check=True, timeout=180)


def check() -> dict:
    info = json.loads(remote(
        "$p=[Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent();"
        "@{admin=$p.IsInRole('Administrators');"
        "desktop=[bool](Get-Process explorer -ErrorAction SilentlyContinue | Where-Object SessionId -ne 0);"
        "locked=[bool](Get-Process LogonUI -ErrorAction SilentlyContinue);"
        "gpu=@(Get-CimInstance Win32_VideoController | ForEach-Object Name) -join ', ';"
        "os=(Get-CimInstance Win32_OperatingSystem).Version} | ConvertTo-Json -Compress"))
    print(info)
    if not info["desktop"]:
        sys.exit("nobody is logged in on the test PC's desktop")
    if info["locked"]:
        sys.exit("the test PC shows the lock screen: unlock it")
    return info


def run(a: argparse.Namespace) -> None:
    info = check()
    remote(f"New-Item -ItemType Directory -Force $HOME/{REMOTE} | Out-Null;"
           "Stop-ScheduledTask HaloWallBench -ErrorAction SilentlyContinue;"
           "Get-Process PresentMon -ErrorAction SilentlyContinue | Stop-Process -Force;"
           f"if (Test-Path $HOME/{REMOTE}/out) {{ Remove-Item $HOME/{REMOTE}/out -Recurse -Force }};"
           # a running exe can't be overwritten
           f"Get-Process halowall -ErrorAction SilentlyContinue | Where-Object Path -like '*\\{REMOTE}\\*' | Stop-Process -Force")
    files = [str(HERE / "agent.ps1"), a.exe]
    if pathlib.Path(a.exe).name.lower() != "halowall.exe":
        sys.exit("--exe must be a halowall.exe")
    pm = LOCAL / "PresentMon.exe"
    use_pm = info["admin"] and pm.exists()
    if use_pm and remote(f"Test-Path $HOME/{REMOTE}/PresentMon.exe") != "True":
        files.append(str(pm))
    scp(*files, f"target:{REMOTE}/")

    scenes, variants = a.scenes.split(","), a.variants.split(",")
    limit = 60 + len(variants) * (8 + len(scenes) * (a.seconds + 6))
    args = (f"-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File `\"$HOME\\{REMOTE}\\agent.ps1`\" "
            f"-Seconds {a.seconds} -Scenes {a.scenes} -Variants {a.variants}")
    if a.set:
        args += f" -Set `\"{a.set}`\""
    remote(f"$act=New-ScheduledTaskAction -Execute powershell.exe -Argument \"{args}\";"
           "$who=New-ScheduledTaskPrincipal -UserId ([Security.Principal.WindowsIdentity]::GetCurrent().Name) "
           "-LogonType Interactive -RunLevel Limited;"
           "$set=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries "
           "-ExecutionTimeLimit (New-TimeSpan -Minutes 30);"
           "Register-ScheduledTask HaloWallBench -Action $act -Principal $who -Settings $set -Force | Out-Null")
    monitor = None
    if use_pm:
        monitor = subprocess.Popen(
            powershell(f"& $HOME/{REMOTE}/PresentMon.exe --output_file $HOME/{REMOTE}/present.csv --qpc_time_ms "
                       "--process_name halowall.exe --process_name dwm.exe --no_console_stats "
                       f"--stop_existing_session --timed {int(limit)} --terminate_after_timed"),
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
        time.sleep(4)
    else:
        print("PresentMon not used (no administrator account or no local/PresentMon.exe)")
    print(f"running, up to {limit:.0f} s ...", flush=True)
    remote("Start-ScheduledTask HaloWallBench")
    deadline = time.time() + limit
    while remote(f"Test-Path $HOME/{REMOTE}/out/done") != "True":
        if time.time() > deadline:
            print("timed out; collecting what is there")
            # The agent restores the settings it replaced when it is next run.
            remote("Stop-ScheduledTask HaloWallBench; Get-Process halowall -ErrorAction SilentlyContinue | Stop-Process -Force")
            break
        time.sleep(3)
    if monitor:  # ends the trace session, so the CSV is flushed
        remote(f"& $HOME/{REMOTE}/PresentMon.exe --terminate_existing_session | Out-Null", check=False)
        try:
            monitor.wait(15)
        except subprocess.TimeoutExpired:
            monitor.kill()
    remote("Unregister-ScheduledTask HaloWallBench -Confirm:$false")

    dest = LOCAL / "results" / f"{datetime.datetime.now():%Y%m%d-%H%M%S}-{a.name}"
    dest.parent.mkdir(parents=True, exist_ok=True)
    scp(f"target:{REMOTE}/out", str(dest))
    if monitor:
        scp(f"target:{REMOTE}/present.csv", str(dest))
    report(dest)


def load_presents(path: pathlib.Path) -> list[tuple[str, float]]:
    if not path.exists():
        return []
    with open(path, encoding="utf-8-sig", newline="") as f:
        rows = csv.DictReader(f)
        column = next((c for c in rows.fieldnames or [] if "QPC" in c.upper()), None)
        if not column:
            sys.exit(f"no QPC time column in {path}: {rows.fieldnames}")
        return [(r["Application"].lower(), float(r[column])) for r in rows if re.match(r"^[\d.]+$", r[column] or "")]


def report(result: pathlib.Path) -> None:
    data = json.loads((result / "result.json").read_text(encoding="utf-8"))
    presents = load_presents(result / "present.csv")
    print(f"\n{result.name}: ok={data['ok']} {data['error']}")
    print(json.dumps(data["env"], ensure_ascii=False))
    print(f"{'variant':8}{'scene':8}{'scene fps':>10}{'halo fps':>10}{'dwm fps':>9}{'gpu %':>8}{'halo %':>8}{'dwm %':>8}{'cpu %':>7}")
    for r in data["runs"]:
        t0, t1 = r["qpcStartMs"], r["qpcEndMs"]

        def fps(app: str) -> str:
            if not presents:
                return "-"
            return f"{1000 * sum(1 for n, t in presents if n == app and t0 <= t < t1) / (t1 - t0):.1f}"

        print(f"{r['variant']:8}{r['scene']:8}{r['sceneFps']:10.1f}{fps('halowall.exe'):>10}{fps('dwm.exe'):>9}"
              f"{r['gpuTotal']:8.1f}{r['gpuHaloWall']:8.1f}{r['gpuDwm']:8.1f}{r['cpuHaloWall']:7.1f}")
    log = result / "halowall.log"
    if log.exists():
        print("GPU times (log variant; its sample readback slows the frame rate down):")
        for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
            if "2s:" in line or "covered" in line:
                print("  " + line)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("check")
    r = sub.add_parser("run")
    r.add_argument("--exe", default=str(HERE.parents[1] / "build/Release/halowall.exe"))
    r.add_argument("--name", default="run")
    r.add_argument("--set", default="", help="settings, e.g. fps=30;radius=100")
    r.add_argument("--scenes", default="idle,drag,color,center")
    r.add_argument("--variants", default="off,on,log")
    r.add_argument("--seconds", type=float, default=6)
    rep = sub.add_parser("report")
    rep.add_argument("dir", nargs="+", type=pathlib.Path)
    a = p.parse_args()
    for value in (getattr(a, "set", ""), getattr(a, "scenes", ""), getattr(a, "variants", "")):
        if not re.fullmatch(r"[\w.=;,]*", value):
            sys.exit(f"unexpected characters in {value!r}")
    if not re.fullmatch(r"[\w.-]+", getattr(a, "name", "x")):
        sys.exit("bad --name")
    if a.cmd == "report":
        for d in a.dir:
            report(d)
    else:
        check() if a.cmd == "check" else run(a)


if __name__ == "__main__":
    main()
