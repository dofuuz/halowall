"""Measures what HaloWall costs a game: records PresentMon and per-process GPU use while the user runs the
game's benchmark, toggling HaloWall and marking the benchmark runs with hotkeys from inside the game.

Usage: python -X utf8 tools/game_bench.py record NAME [--states off,on] [--exe PATH] [--minutes 60]
       python -X utf8 tools/game_bench.py report RESULT_DIR [RESULT_DIR ...] [--merge] [--skip 3]

Hotkeys while recording (work while the game has focus):
  Pause        next HaloWall state (--states; starts off; refused during a marked run)
  Scroll Lock  mark the start / end of a benchmark run
  Ctrl+C in the terminal (or --minutes) ends the session.
Results: build/game_bench/<time>-<NAME>/ (present.csv, gpu.csv, halowall-N.log per start, session.log, events.json).
PresentMon: tools/remote/local/PresentMon.exe (needs admin or the Performance Log Users group).
"""
import argparse
import base64
import collections
import csv
import ctypes
import datetime
import json
import pathlib
import queue
import statistics
import subprocess
import sys
import threading
import time
import winsound

ROOT = pathlib.Path(__file__).resolve().parent.parent
PRESENTMON = ROOT / "tools/remote/local/PresentMon.exe"
OUT = ROOT / "build/game_bench"
VK_PAUSE, VK_SCROLL = 0x13, 0x91
# HaloWall states Pause steps through (--states); see --bench in src/display_worker.h
STATE_ARGS = {"off": [], "on": [], "nopresent": ["--bench", "nopresent"], "capture": ["--bench", "capture"],
              "fps30": ["--fps", "30"], "fps20": ["--fps", "20"], "fps15": ["--fps", "15"],
              "capture30": ["--bench", "capture", "--capture-fps", "30"], "cap30": ["--capture-fps", "30"],
              "quarter": ["--quarter", "1"]}
IGNORED_APPS = {"halowall.exe", "dwm.exe", "<unknown>", "code.exe", "firefox.exe", "chrome.exe", "msedge.exe",
                "explorer.exe", "presentmon.exe"}

user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32


def qpc_ms() -> float:
    c, f = ctypes.c_int64(), ctypes.c_int64()
    kernel32.QueryPerformanceCounter(ctypes.byref(c))
    kernel32.QueryPerformanceFrequency(ctypes.byref(f))
    return c.value * 1000.0 / f.value


_said: "queue.Queue[str | None]" = queue.Queue()


def _say_loop() -> None:
    for msg in iter(_said.get, None):
        print(msg, flush=True)


_said_file = None  # session.log in the result folder: written at once, the console may lag behind


def say(msg: str) -> None:
    """Prints from another thread: a blocked console (e.g. text selected in it) must not stop the hotkey loop."""
    _said.put(msg)
    if _said_file:
        _said_file.write(msg + "\n")
        _said_file.flush()


def pressed(vk: int) -> bool:
    return bool(user32.GetAsyncKeyState(vk) & 0x8000)


def kill_halowall() -> None:
    subprocess.run(["powershell", "-NoProfile", "-Command",
                    # wait for the exit: a copy started while the old one holds the mutex shows "already running"
                    "Get-Process halowall* -ErrorAction SilentlyContinue | Stop-Process -Force -PassThru | "
                    "Wait-Process -Timeout 5 -ErrorAction SilentlyContinue"], check=False)


# One Get-Counter call per sample re-expands the wildcard, so processes started later are included.
SAMPLER = r"""
$f = [Diagnostics.Stopwatch]::Frequency
while ($true) {
  $s = Get-Counter '\GPU Engine(*engtype_3D)\Utilization Percentage' -ErrorAction SilentlyContinue
  $t = [Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / $f
  $agg = @{}
  foreach ($c in $s.CounterSamples) { if ($c.InstanceName -match 'pid_(\d+)_') { $agg[$matches[1]] += $c.CookedValue } }
  foreach ($k in $agg.Keys) { if ($agg[$k] -gt 0) { '{0:F1},{1},{2:F2}' -f $t, $k, $agg[$k] } }
  [Console]::Out.Flush()
}
"""


def record(a: argparse.Namespace) -> None:
    if not PRESENTMON.exists():
        sys.exit(f"missing {PRESENTMON}")
    exe = pathlib.Path(a.exe).resolve()
    if not exe.exists():
        sys.exit(f"missing {exe}")
    out = OUT / f"{datetime.datetime.now():%Y%m%d-%H%M%S}-{a.name}"
    out.mkdir(parents=True)
    log_path = out / "halowall-0.log"
    events = {"exe": str(exe), "exe_mtime": time.ctime(exe.stat().st_mtime), "marks": [], "toggles": [],
              "halowall_pids": [], "log": []}

    kill_halowall()
    limit = a.minutes * 60
    pm = subprocess.Popen([str(PRESENTMON), "--output_file", str(out / "present.csv"), "--qpc_time_ms",
                           "--no_console_stats", "--stop_existing_session", "--timed", str(int(limit) + 30),
                           "--terminate_after_timed"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
    gpu_file = open(out / "gpu.csv", "w", encoding="utf-8")
    sampler = subprocess.Popen(["powershell", "-NoProfile", "-EncodedCommand",
                                base64.b64encode(SAMPLER.encode("utf-16-le")).decode("ascii")],
                               stdout=gpu_file, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
    time.sleep(2)
    if pm.poll() is not None:
        sys.exit("PresentMon exited at once (permissions? another session?)")

    states = a.states.split(",")
    if any(s not in STATE_ARGS for s in states):
        sys.exit(f"--states: any of {', '.join(STATE_ARGS)}")
    # the session starts with HaloWall off; the first Pause goes to the first state that isn't off
    state, marked_state = "off", "off"
    state_i = 0 if states[0] == "off" else -1
    lit = [s for s in states if s != "off"]  # short beeps after the start sound: index in this list
    halo = None
    log_pos = 0
    marked_since = None
    prev = {VK_PAUSE: False, VK_SCROLL: False}
    start = time.time()
    last_status = 0.0
    print(f"recording to {out}\n  Pause = next HaloWall state ({' > '.join(states)}; now off), "
          f"Scroll Lock = mark run start/end, Ctrl+C = end", flush=True)
    global _said_file
    _said_file = open(out / "session.log", "w", encoding="utf-8")
    threading.Thread(target=_say_loop, daemon=True).start()
    try:
        while time.time() - start < limit:
            now = qpc_ms()
            edges = {}
            for vk in prev:
                p = pressed(vk)
                edges[vk] = p and not prev[vk]
                prev[vk] = p
            if edges[VK_PAUSE]:
                if marked_since is not None:
                    winsound.Beep(300, 400)  # refused: a run is being marked
                else:
                    if halo is not None:
                        kill_halowall()
                        halo = None
                    state_i = (state_i + 1) % len(states)
                    state = states[state_i]
                    events["toggles"].append([now, state])
                    if state == "off":
                        winsound.Beep(1600, 120)
                        winsound.Beep(1200, 120)
                    else:
                        # each start truncates its log: one file per start
                        log_path = out / f"halowall-{len(events['halowall_pids']) + 1}.log"
                        log_pos = 0
                        halo = subprocess.Popen([str(exe), "--log", str(log_path), *STATE_ARGS[state]],
                                                cwd=str(exe.parent))
                        events["halowall_pids"].append(halo.pid)
                        winsound.Beep(1200, 120)
                        winsound.Beep(1600, 120)
                        for _ in range(lit.index(state)):  # first state: none, then one more per state
                            time.sleep(0.08)
                            winsound.Beep(2000, 80)
                    say(f"  {time.time() - start:6.0f}s HaloWall {state}")
            if edges[VK_SCROLL]:
                if marked_since is None:
                    marked_since = now
                    marked_state = state
                    winsound.Beep(1000, 150)
                    say(f"  {time.time() - start:6.0f}s run start (HaloWall {state})")
                else:
                    events["marks"].append([marked_since, now, marked_state])
                    say(f"  {time.time() - start:6.0f}s run end: {(now - marked_since) / 1000:.1f} s, "
                          f"{len(events['marks'])} runs")
                    marked_since = None
                    winsound.Beep(700, 150)
            if halo is not None and halo.poll() is not None:
                say(f"  !! HaloWall exited (code {halo.returncode})")
                events["toggles"].append([now, "exited"])
                halo = None
                state = "exited"
                winsound.Beep(200, 800)
            if log_path.exists():  # stamp the stats lines with QPC time as they arrive
                with open(log_path, "r", encoding="utf-8", errors="replace") as f:
                    f.seek(log_pos)
                    chunk = f.read()
                    if chunk.endswith("\n"):
                        log_pos = f.tell()
                        events["log"] += [[now, line] for line in chunk.splitlines() if line.strip()]
            if time.time() - last_status >= 30:
                last_status = time.time()
                say(f"  {time.time() - start:6.0f}s status: PresentMon {'running' if pm.poll() is None else 'STOPPED'}"
                      f", HaloWall {state}, runs {len(events['marks'])}")
            time.sleep(0.02)
    except KeyboardInterrupt:
        pass
    finally:
        kill_halowall()
        subprocess.run([str(PRESENTMON), "--terminate_existing_session"], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, check=False)
        try:
            pm.wait(15)
        except subprocess.TimeoutExpired:
            pm.kill()
        sampler.kill()
        gpu_file.close()
        dwm = subprocess.run(["powershell", "-NoProfile", "-Command", "(Get-Process dwm).Id -join ','"],
                             capture_output=True, text=True).stdout.strip()
        events["dwm_pids"] = [int(p) for p in dwm.split(",") if p]
        (out / "events.json").write_text(json.dumps(events, indent=1), encoding="utf-8")
        print(f"done: {len(events['marks'])} runs in {out}", flush=True)


def pct(values: list[float], p: float) -> float:
    s = sorted(values)
    return s[min(len(s) - 1, int(p / 100 * len(s)))]


def num(v: str) -> float | None:
    try:
        return float(v)
    except ValueError:
        return None


def report(a: argparse.Namespace) -> None:
    merged = collections.defaultdict(list)  # --merge: the runs of all sessions together
    for d in map(pathlib.Path, a.dirs):
        ev = json.loads((d / "events.json").read_text(encoding="utf-8"))
        halo_pids = set(ev["halowall_pids"])
        rows = []
        with open(d / "present.csv", newline="", encoding="utf-8-sig", errors="replace") as f:
            for r in csv.DictReader(f):
                t = num(r["CPUStartQPCTimeInMs"])
                if t is not None:
                    rows.append((t, r))
        gpu = []
        with open(d / "gpu.csv", encoding="utf-8") as f:
            for line in f:
                p = line.strip().split(",")
                if len(p) == 3:
                    gpu.append((float(p[0]), int(p[1]), float(p[2])))
        print(f"\n== {d.name}  (exe {ev['exe_mtime']})")
        print(f"{'run':>3} {'HaloWall':>9} {'sec':>5} {'game':<18} {'fps':>7} {'1%low':>7} {'0.1%':>7} {'gpuMs':>6} "
              f"{'mode':<40} | {'HW pres/s':>9} {'HW gpuMs':>8} {'HW gpu%':>7} {'game%':>6} {'dwm%':>5} | log")
        by_state = merged if a.merge else collections.defaultdict(list)
        for i, (t0, t1, label) in enumerate(ev["marks"], 1):
            if isinstance(label, bool):  # sessions recorded before --states
                label = "on" if label else "off"
            on = label != "off"
            if i in a.skip:
                print(f"{i:>3} skipped")
                continue
            sel =[r for t, r in rows if t0 <= t < t1]
            apps = collections.Counter((r["Application"], r["ProcessID"]) for r in sel
                                       if (r["Application"].lower() == a.game.lower() if a.game
                                           else r["Application"].lower() not in IGNORED_APPS))
            if not apps:
                print(f"{i:>3} no game presents")
                continue
            (app, pid), _ = apps.most_common(1)[0]
            g = [r for r in sel if r["ProcessID"] == pid]
            ft = [v for r in g if (v := num(r["MsBetweenPresents"])) is not None]
            busy = [v for r in g if (v := num(r["MsGPUBusy"])) is not None]
            modes = collections.Counter(r["PresentMode"] for r in g)
            mode, n = modes.most_common(1)[0]
            secs = (t1 - t0) / 1000
            hw = [r for r in sel if r["Application"].lower() == "halowall.exe"]
            hw_busy = [v for r in hw if (v := num(r["MsGPUBusy"])) is not None]
            gsel = [(p, u) for t, p, u in gpu if t0 <= t < t1]
            samples = max(1, len({t for t, _, _ in gpu if t0 <= t < t1}))

            def util(pids: set[int]) -> float:
                return sum(u for p, u in gsel if p in pids) / samples
            log = [line for t, line in ev["log"] if t0 <= t < t1]
            renders = sum(int(x.split("renders=")[1].split()[0]) for x in log if "renders=" in x)
            state = {}  # per monitor at the run's start: paused (desktop covered) or active
            for t, line in ev["log"]:
                if t >= t0:
                    break
                if line.startswith("[") and ("pausing" in line or "resuming" in line or "built:" in line):
                    state[line[1:line.index("]")]] = "paused" if "pausing" in line else "active"
            if not on:
                state = {}
            paused = " ".join(f"m{k}:{v}" for k, v in sorted(state.items())) + \
                "".join(f" ({x[4:]})" for x in log if "pausing" in x or "resuming" in x)
            res = {
                "fps": 1000 / statistics.mean(ft), "low1": 1000 / pct(ft, 99), "low01": 1000 / pct(ft, 99.9),
                "gpuMs": statistics.mean(busy) if busy else 0.0,
                "hw_pps": len(hw) / secs, "hw_ms": statistics.mean(hw_busy) if hw_busy else 0.0,
                "hw_pct": util(halo_pids), "game_pct": util({int(pid)}), "dwm_pct": util(set(ev.get("dwm_pids", []))),
            }
            by_state[label].append(res)
            print(f"{i:>3} {label:>9} {secs:5.0f} {app[:18]:<18} {res['fps']:7.1f} {res['low1']:7.1f} "
                  f"{res['low01']:7.1f} {res['gpuMs']:6.2f} {f'{mode} {100 * n / len(g):.0f}%'[:40]:<40} | "
                  f"{res['hw_pps']:9.1f} {res['hw_ms']:8.3f} {res['hw_pct']:7.2f} {res['game_pct']:6.1f} "
                  f"{res['dwm_pct']:5.1f} | renders {renders} {paused}")
        if not a.merge:
            summarize(by_state)
    if a.merge:
        print("\n== merged: " + ", ".join(pathlib.Path(d).name for d in a.dirs))
        summarize(merged)


def summarize(by_state: dict) -> None:
    off = statistics.mean(r["fps"] for r in by_state["off"]) if by_state.get("off") else None
    for label, runs in sorted(by_state.items(), key=lambda kv: list(STATE_ARGS).index(kv[0])
                              if kv[0] in STATE_ARGS else 99):
        cells = []
        for k in ("fps", "low1", "low01", "gpuMs", "hw_pct", "dwm_pct"):
            vals = [r[k] for r in runs]
            sd = statistics.stdev(vals) if len(vals) > 1 else 0.0
            cells.append(f"{k} {statistics.mean(vals):.2f}±{sd:.2f}")
        change = ""
        if off and label != "off":
            change = f"  => fps {100 * (statistics.mean(r['fps'] for r in runs) - off) / off:+.2f}% vs off"
        print(f"    {label:>9} ({len(runs)} runs): " + ", ".join(cells) + change)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("record")
    r.add_argument("name")
    r.add_argument("--exe", default=str(ROOT / "build/Release/halowall.exe"))
    r.add_argument("--minutes", type=float, default=60)
    r.add_argument("--states", default="off,on", help="HaloWall states Pause cycles through, e.g. "
                   "off,on,nopresent,capture (on = normal, nopresent = no presents, capture = capture only, "
                   "fpsN = frame_rate N, capture30 = capture only at 30 frames/s, cap30 = normal but capture at 30/s, quarter = swap chain at 1/4 res); the session starts off either way")
    p = sub.add_parser("report")
    p.add_argument("dirs", nargs="+")
    p.add_argument("--game", default="", help="exe name of the game (default: the busiest presenter)")
    p.add_argument("--skip", type=lambda s: {int(x) for x in s.split(",")}, default=set(),
                   help="run numbers to leave out, e.g. 3,5 (applies to every session)")
    p.add_argument("--merge", action="store_true", help="summarize the runs of all sessions together "
                   "(e.g. new states against off/on from an earlier session)")
    a = ap.parse_args()
    record(a) if a.cmd == "record" else report(a)


if __name__ == "__main__":
    main()
