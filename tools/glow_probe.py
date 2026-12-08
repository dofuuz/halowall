"""Measures how steady the glow around a moving window is.

Opens a test window (solid color, color blocks or a dark-mode page), moves it horizontally (or vertically, --axis y)
and screenshots the area around it. The glow beside the window (away from its corners) should look the same wherever
the window is; the script reports the mean brightness of bands on its four sides per screenshot.

  scan     step the window, wait for the glow to settle, capture: brightness as a function of position
  drag     move the window at a constant speed and capture continuously: brightness over time
  profile  don't move it: the glow's falloff beside the window (compare builds)

Fine patterns across the motion (text lines in a vertical move: --axis y --color dark) show aliasing in the glow's
levels (M18).

usage: .venv/Scripts/python tools/glow_probe.py scan|drag|profile [--out results.csv] [--speed px/s] ...
HaloWall must be running and the desktop around the window visible (--minimize-all hides the other windows and brings
them back afterwards).
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import subprocess
import sys
import time

import mss
import numpy as np

user32 = ctypes.windll.user32
dwmapi = ctypes.windll.dwmapi
TITLE = "HaloWallGlowProbe"
SWP_NOSIZE, SWP_NOZORDER, SWP_NOACTIVATE = 0x1, 0x4, 0x10
DWMWA_EXTENDED_FRAME_BOUNDS = 9

TK_WINDOW = f"""
import tkinter as tk
r = tk.Tk()
r.title({TITLE!r})
color, geometry = __import__('sys').argv[1:3]
r.geometry(geometry)
if color == 'blocks':  # varied content: wrong sampling positions change the colors
    import random
    random.seed(1)
    c = tk.Canvas(r, highlightthickness=0, bg='black')
    c.pack(fill='both', expand=True)
    for y in range(0, 1200, 48):
        for x in range(0, 2000, 48):
            c.create_rectangle(x, y, x + 48, y + 48, width=0, fill='#%02x%02x%02x' % tuple(random.choice((0, 60, 255)) for _ in range(3)))
elif color == 'dark':  # dark mode app: #191919 page, #272727 bars, gray text lines
    import random
    random.seed(1)
    c = tk.Canvas(r, highlightthickness=0, bg='#191919')
    c.pack(fill='both', expand=True)
    c.create_rectangle(0, 0, 2000, 40, width=0, fill='#272727')
    c.create_rectangle(0, 40, 250, 1200, width=0, fill='#272727')
    for y in range(70, 1200, 22):
        c.create_rectangle(20, y, 20 + random.randint(80, 200), y + 8, width=0, fill='#9a9a9a')
        c.create_rectangle(280, y, 280 + random.randint(200, 1400), y + 8, width=0, fill='#cccccc')
else:
    r.configure(bg=color)
r.mainloop()
"""


def frame_bounds(hwnd):
    r = wt.RECT()
    dwmapi.DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, ctypes.byref(r), ctypes.sizeof(r))
    return r.left, r.top, r.right, r.bottom


def move(hwnd, x, y):
    user32.SetWindowPos(hwnd, None, int(x), int(y), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)


def mouse_button(down):
    user32.mouse_event(0x2 if down else 0x4, 0, 0, 0, 0)  # MOUSEEVENTF_LEFTDOWN / LEFTUP


SIDES = ("top", "bottom", "left", "right")


class Probe:
    """Screenshots a fixed area; measures bands just outside each side of the window, away from its corners."""

    def __init__(self, area, band_gap, band_depth, band_margin, color=None):
        self.sct = mss.MSS()
        self.color = color  # solid window color (B, G, R): find the window in the screenshot itself
        self.area = area  # left, top, right, bottom (screen)
        self.gap, self.depth, self.margin = band_gap, band_depth, band_margin

    def grab(self):
        l, t, r, b = self.area
        img = self.sct.grab({"left": l, "top": t, "width": r - l, "height": b - t})
        return np.frombuffer(img.bgra, np.uint8).reshape(img.height, img.width, 4)[:, :, :3].astype(np.float32)

    def bands(self, img, rect):
        l, t, r, b = (v - o for v, o in zip(rect, self.area[:2] * 2))
        g, d, m = self.gap, self.depth, self.margin
        if self.color is not None:
            # The window as drawn in this screenshot; the rect queried next to it is often off by several px.
            inside = np.nonzero((np.abs(img[(t + b) // 2] - self.color) < 12).all(axis=1))[0]
            if len(inside):
                l, r = inside[0], inside[-1] + 1
        if t < 0:  # strip: only the sides
            return (np.nan, np.nan, img[:, l - g - d:l - g].mean(), img[:, r + g:r + g + d].mean())
        return (img[t - g - d:t - g, l + m:r - m].mean(), img[b + g:b + g + d, l + m:r - m].mean(),
                img[t + m // 2:b - m // 2, l - g - d:l - g].mean(), img[t + m // 2:b - m // 2, r + g:r + g + d].mean())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("mode", choices=["scan", "drag", "profile"])
    p.add_argument("--out", default="")
    p.add_argument("--color", default="#ff7020", help="window color, or 'blocks' for random colored blocks")
    p.add_argument("--mouse", action="store_true", help="drag: drag the title bar with the mouse (modal move loop)")
    p.add_argument("--x0", type=int, default=900)
    p.add_argument("--y", type=int, default=900)
    p.add_argument("--w", type=int, default=1000)
    p.add_argument("--h", type=int, default=500)
    p.add_argument("--range", type=int, default=600, help="px the window travels")
    p.add_argument("--axis", choices=["x", "y"], default="x", help="direction the window travels")
    p.add_argument("--step", type=int, default=8, help="scan: px per step")
    p.add_argument("--wait", type=float, default=0.5, help="scan: s to wait after each step")
    p.add_argument("--speed", type=float, default=600, help="drag: px/s")
    p.add_argument("--passes", type=int, default=2, help="drag: back-and-forth passes")
    p.add_argument("--minimize-all", action="store_true")
    p.add_argument("--strip", action="store_true", help="screenshot only a strip through the window: left/right only")
    p.add_argument("--frames", default="", help="drag: save every screenshot (1/2 size) to this folder")
    a = p.parse_args()

    tray = user32.FindWindowW("Shell_TrayWnd", None)
    if a.minimize_all:
        user32.SendMessageW(tray, 0x111, 419, 0)  # WM_COMMAND: minimize all
        time.sleep(1)
    win = subprocess.Popen([sys.executable, "-c", TK_WINDOW, a.color, f"{a.w}x{a.h}+{a.x0}+{a.y}"])
    try:
        hwnd = 0
        for _ in range(100):
            hwnd = user32.FindWindowW(None, TITLE)
            if hwnd:
                break
            time.sleep(0.05)
        if not hwnd:
            sys.exit("test window not found")
        user32.SetForegroundWindow(hwnd)
        time.sleep(1.5)
        l, t, r, b = frame_bounds(hwnd)
        w = r - l
        pad = 300
        ax = a.axis == "y"
        at = lambda d: (a.x0 + (0 if ax else d), a.y + (d if ax else 0))  # window position after d px
        area = (l - pad, t - pad, r + pad + (0 if ax else a.range), b + pad + (a.range if ax else 0))
        if a.strip:  # a thin strip through the middle of the window: quick screenshots, only the sides measured
            area = (area[0], (t + b) // 2 - 40, area[2], (t + b) // 2 + 40)
        color = None
        if a.color.startswith("#"):
            color = np.array([int(a.color[i:i + 2], 16) for i in (5, 3, 1)], np.float32)
        probe = Probe(area, band_gap=30, band_depth=120, band_margin=250, color=color)
        if a.mode == "profile":
            img = probe.grab()
            lo, to, ro, bo = l - area[0], t - area[1], r - area[0], b - area[1]
            dist = [d for d in (5, 20, 50, 100, 150, 200, 250, 300) if d < pad]
            print("glow beside the still window, sRGB 0-255 (mean of the channels), at", dist, "px")
            print("  right", [round(float(img[to + 150:bo - 150, ro + d].mean()), 1) for d in dist])
            print("  above", [round(float(img[to - d, lo + 250:ro - 250].mean()), 1) for d in dist])
            return
        rows, shots = [], []
        start = time.perf_counter()
        if a.mode == "scan":
            for i, dx in enumerate(list(range(0, a.range + 1, a.step))):
                move(hwnd, *at(dx))
                time.sleep(a.wait)
                rect = frame_bounds(hwnd)
                rows.append((time.perf_counter() - start, rect[1] - t if ax else rect[0] - l, *probe.bands(probe.grab(), rect)))
        else:
            period = 2 * a.range / a.speed
            grab = (l + w // 3, t + 12)  # on the title bar
            if a.mouse:
                user32.SetCursorPos(*grab)
                time.sleep(0.1)
                mouse_button(True)
                time.sleep(0.1)
                start = time.perf_counter()
            end = start + a.passes * period
            while (now := time.perf_counter()) < end:
                ph = ((now - start) % period) / period
                dx = a.range * (2 * ph if ph < 0.5 else 2 - 2 * ph)
                if a.mouse:
                    user32.SetCursorPos(grab[0] + (0 if ax else int(dx)), grab[1] + (int(dx) if ax else 0))
                else:
                    move(hwnd, *at(dx))
                img = probe.grab()
                if a.frames:
                    shots.append(img[::2, ::2].astype(np.uint8))
                rect = frame_bounds(hwnd)
                rows.append((time.perf_counter() - start, rect[1] - t if ax else rect[0] - l, *probe.bands(img, rect)))
            if a.mouse:
                mouse_button(False)
        if len(rows) < 3:
            sys.exit("too few screenshots to measure")
        v = np.array([row[2:] for row in rows])
        print(f"{a.mode}: {len(v)} shots; band brightness, sRGB 0-255 (|step| = change between shots)")
        for k, side in enumerate(SIDES):
            if np.isnan(v[:, k]).all():
                continue
            x, dx = v[:, k], np.abs(np.diff(v[:, k]))
            # Flicker: what is left after a moving average over ~0.2 s (slow changes such as direction turns removed).
            n = max(3, int(0.2 * len(x) / (rows[-1][0] - rows[0][0])) | 1)
            hf = (x - np.convolve(x, np.ones(n) / n, "same"))[n:-n]
            print(f"  {side:7} mean {x.mean():6.2f}  std {x.std():5.2f}  min {x.min():6.2f}  max {x.max():6.2f}"
                  f"  mean |step| {dx.mean():5.2f}  max |step| {dx.max():5.2f}  flicker (rms) {hf.std():5.2f}")
        if a.frames:
            from pathlib import Path
            from PIL import Image
            Path(a.frames).mkdir(parents=True, exist_ok=True)
            for i, shot in enumerate(shots):
                Image.fromarray(shot[:, :, ::-1]).save(Path(a.frames) / f"{i:04d}.png")
        if a.out:
            with open(a.out, "w", encoding="utf-8") as f:
                f.write("t,dx," + ",".join(SIDES) + "\n")
                for row in rows:
                    f.write(f"{row[0]:.4f},{row[1]}," + ",".join(f"{x:.3f}" for x in row[2:]) + "\n")
    finally:
        win.terminate()
        if a.minimize_all:
            time.sleep(0.5)
            user32.SendMessageW(tray, 0x111, 416, 0)  # undo minimize all


if __name__ == "__main__":
    main()
