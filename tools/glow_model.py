"""1D model of HaloWall's glow pipeline, to see how the glow beside a window depends on the window's position
against the emission grid (M18).

A window moves through 64 px of positions along one axis; for each position the model builds the content texels
(8 px, screen grid), the emission (exact coverage, inner part stretched over the window), the levels (downsample +
blur sigma 2), the glow (B-spline upsampling, level weights fitted like FitLevelWeights in renderer.cpp) and reports
the glow's spread over the positions at several distances beside the window (sRGB 0-255).

usage: .venv/Scripts/python tools/glow_model.py [--content text] [--mips box gauss tent] [--read nearest] ...
  --mips box    mips of the raw emission, 2x2 average (GenerateMips, before M18)
         gauss  level k+1 = blurred level k, 2x2 average (Gaussian pyramid)
         tent   level k+1 = raw level k, [1 3 3 1] / 8 per axis
"""
import argparse
import math

import numpy as np

S, PAD, LEVELS = 8, 32, 7  # AMBI_EMIT_SCALE, AMBI_EMIT_PAD, AMBI_BLUR_LEVELS
SCREEN = 2048
N = SCREEN // S + 2 * PAD


def level_sigmas(mips):
    """Spread of blurred level i in its texels (with the B-spline), as FitLevelWeights assumes it."""
    out, v = [], 1 / 12  # level 0: a box of one texel
    for _ in range(LEVELS):
        blurred = v + 4
        out.append(math.sqrt(blurred + 1 / 3))
        if mips == "gauss":
            v = (blurred + 1 / 4) / 4
        elif mips == "tent":
            v = (v + 3 / 4) / 4
        else:
            v = (v + 1 / 4) / 4
    return out


def fit_weights(radius, mips):
    sig = level_sigmas(mips)
    d = np.linspace(0, 6 * radius, 96)
    x = d / radius
    cut = np.clip((x - 2.5) / 1.5, 0, 1)
    target = 1 / (1 + x * x) * (1 - cut * cut * (3 - 2 * cut))
    w2 = 1 / (target + 0.05) ** 2
    a = np.array([[0.5 * math.erfc(dd / (sig[i] * S * 2 ** i * math.sqrt(2))) for i in range(LEVELS)] for dd in d])
    g = (a * w2[:, None]).T @ a
    h = (a * w2[:, None]).T @ target
    w = np.zeros(LEVELS)
    for _ in range(500):  # projected Gauss-Seidel
        for i in range(LEVELS):
            w[i] = max(0, (h[i] - g[i] @ w + g[i, i] * w[i]) / g[i, i])
    return w


def blur(v):
    k = np.exp(-np.arange(-6, 7) ** 2 / 8.0)
    k /= k.sum()
    return np.convolve(np.pad(v, 6, mode="edge"), k, mode="valid")


def downsample(v, mips):
    n = len(v) // 2
    if mips == "tent":
        p = np.pad(v, 2, mode="edge")
        i = 2 * np.arange(n) + 2
        return (p[i - 1] + 3 * p[i] + 3 * p[i + 1] + p[i + 2]) / 8
    return 0.5 * (v[0::2] + v[1::2])


def bspline(v, x):
    """Cubic B-spline sample of v at texel coordinates x (texel centers at i + 0.5)."""
    st = x - 0.5
    i = np.floor(st).astype(int)
    f = st - i
    c = lambda j: v[np.clip(j, 0, len(v) - 1)]
    return ((1 - f) ** 3 / 6 * c(i - 1) + (4 - 6 * f * f + 3 * f ** 3) / 6 * c(i) +
            (1 + 3 * f + 3 * f * f - 3 * f ** 3) / 6 * c(i + 1) + f ** 3 / 6 * c(i + 2))


def glow(emit, xs, weights, mips):
    out = np.zeros(len(xs))
    lvl, blurred = emit, None
    for k in range(LEVELS):
        if k:
            lvl = downsample(blurred if mips == "gauss" else lvl, mips)
        blurred = blur(lvl)
        out += weights[k] * bspline(blurred, (xs / S + PAD) / 2 ** k)
    return out


def window_content(kind, width, rng):
    if kind == "solid":
        return np.full(width, 0.5)
    if kind == "stripes":  # random brightness every 12 px, a dark scroll bar at the end
        c = np.repeat(rng.uniform(0.02, 1.0, width // 12 + 1), 12)[:width]
        c[-17:] = 0.05
        return c
    c = np.full(width, 0.0097)  # text: #191919 page, 8 px lines every 22 px, #272727-ish bar at the start
    for y in range(70, width, 22):
        c[y:y + 8] = 0.6
    c[:40] = 0.02
    return c


def run(x0, content, inset, read, weights, mips, dist):
    width = len(content)
    l, r = x0, x0 + width
    il, ir = l + inset, r - inset
    screen = np.zeros(SCREEN)
    screen[l:r] = content
    inner = np.zeros(SCREEN, bool)
    inner[il:ir] = True
    cont = np.zeros(N)  # content_ps: mean of the inner pixels per texel
    for t in range(N):
        lo = (t - PAD) * S
        if 0 <= lo and lo + S <= SCREEN and inner[lo:lo + S].any():
            cont[t] = screen[lo:lo + S][inner[lo:lo + S]].mean()
    tlo, thi = il // S + PAD, -(-ir // S) - 1 + PAD
    emit = np.zeros(N)  # emit_ps
    for t in range(N):
        lo, hi = (t - PAD) * S, (t - PAD + 1) * S
        cov = max(0, min(hi, r) - max(lo, l)) / S
        if cov <= 0:
            continue
        src = il + ((lo + hi) / 2 - l) / (r - l) * (ir - il)
        if read == "nearest":
            e = cont[min(max(int(src // S) + PAD, tlo), thi)]
        else:  # bilinear between the inner texel centers
            u = min(max(src / S + PAD - 0.5, tlo), thi)
            i0 = int(u)
            e = cont[i0] + (cont[min(i0 + 1, thi)] - cont[i0]) * (u - i0)
        emit[t] = e * cov
    xs = np.concatenate([l - dist, r + dist]).astype(float)
    return glow(emit, xs, weights, mips)


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055) * 255


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--content", nargs="+", default=["solid", "text"], choices=["solid", "stripes", "text"])
    p.add_argument("--mips", nargs="+", default=["box", "gauss", "tent"], choices=["box", "gauss", "tent"])
    p.add_argument("--read", default="nearest", choices=["nearest", "bilinear"])
    p.add_argument("--inset", type=int, default=0)
    p.add_argument("--radius", type=float, default=75)
    p.add_argument("--width", type=int, default=600, help="window size along the motion, px")
    a = p.parse_args()
    dist = np.array([10, 30, 60, 100, 150, 250])
    print(f"glow beside the window at {dist.tolist()} px over 64 positions: std / peak-to-peak, sRGB 0-255")
    for mips in a.mips:
        weights = fit_weights(a.radius, mips)
        print(f"{mips}: level weights {np.round(weights, 3).tolist()}")
        for kind in a.content:
            content = window_content(kind, a.width, np.random.default_rng(1))
            v = np.array([srgb(run(500 + x, content, a.inset, a.read, weights, mips, dist)) for x in range(64)])
            sd, pp = v.std(0), np.ptp(v, 0)
            for side, sl in (("before", slice(0, 6)), ("after", slice(6, 12))):
                print(f"  {kind:8} {side:6} std {np.round(sd[sl], 2).tolist()}  p-p {np.round(pp[sl], 1).tolist()}")


if __name__ == "__main__":
    main()
