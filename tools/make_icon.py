"""Draws res/app.ico and the MSIX logos in res/package/: a dark window with a colorful glow around it,
rendered separately at each size.

Usage: python tools/make_icon.py   (needs Pillow and NumPy)
"""
import colorsys
import os

import numpy as np
from PIL import Image

SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
# MSIX logos (file name -> size). The icon has a transparent margin of its own, so tiles use it as is.
# targetsize-N: taskbar, Start list and Explorer; altform-unplated: the same without the accent-colored plate.
PACKAGE = {f'Square44x44Logo.scale-{s}.png': n for s, n in [(100, 44), (200, 88)]}
for n in [16, 24, 32, 48, 256]:
    PACKAGE[f'Square44x44Logo.targetsize-{n}.png'] = n
    PACKAGE[f'Square44x44Logo.targetsize-{n}_altform-unplated.png'] = n
PACKAGE.update({f'Square150x150Logo.scale-{s}.png': n for s, n in [(100, 150), (200, 300)]})
PACKAGE.update({f'StoreLogo.scale-{s}.png': n for s, n in [(100, 50), (200, 100)]})
SUPERSAMPLE = 4


def render(size: int) -> Image.Image:
    n = size * SUPERSAMPLE
    y, x = np.mgrid[0:n, 0:n] / n + 0.5 / n  # pixel centers in [0, 1)

    # Window rectangle, a bit wider than tall; it keeps a margin for the glow.
    l, r, t, b = 0.24, 0.76, 0.30, 0.70
    dx = np.maximum(np.maximum(l - x, x - r), 0)
    dy = np.maximum(np.maximum(t - y, y - b), 0)
    dist = np.hypot(dx, dy)
    inside = (x >= l) & (x <= r) & (y >= t) & (y <= b)

    # Glow: hue goes around the window (warm at the bottom, cool at the top), fading with distance.
    angle = np.arctan2(y - 0.5, x - 0.5)
    hue = (angle / (2 * np.pi) + 0.08) % 1.0
    rgb = np.stack(np.vectorize(colorsys.hsv_to_rgb)(hue, 0.8, 1.0), axis=-1)
    falloff = 0.11 if size > 24 else 0.14  # a wider glow at tray sizes stays visible
    fade = np.clip((0.26 - dist) / 0.10, 0, 1)  # reach zero smoothly before the icon's edge
    alpha = np.exp(-dist / falloff) * fade * fade * (3 - 2 * fade)
    alpha = np.where(inside, 1.0, alpha)

    # Window: dark body, lighter title bar, thin light border (at least ~1 px at 16 px).
    body = np.array([0.11, 0.11, 0.14])
    title = np.array([0.24, 0.24, 0.30])
    border = np.array([0.85, 0.86, 0.90])
    bw = max(1.0 / size, 0.012)
    win = np.where((y < t + 0.09)[..., None], title, body)
    edge = inside & ((x - l < bw) | (r - x < bw) | (y - t < bw) | (b - y < bw))
    win = np.where(edge[..., None], border, win)
    color = np.where(inside[..., None], win, rgb)

    img = np.dstack([color, alpha]).astype(np.float64)
    # Average the supersamples with premultiplied alpha so edges don't darken.
    pre = img.copy()
    pre[..., :3] *= pre[..., 3:4]
    pre = pre.reshape(size, SUPERSAMPLE, size, SUPERSAMPLE, 4).mean(axis=(1, 3))
    a = pre[..., 3:4]
    out = np.where(a > 0, pre[..., :3] / np.maximum(a, 1e-6), 0)
    out = np.dstack([out, a])
    return Image.fromarray((np.clip(out, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')


def main() -> None:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    images = [render(s) for s in SIZES]
    path = os.path.join(root, 'res', 'app.ico')
    images[-1].save(path, format='ICO', sizes=[(s, s) for s in SIZES], append_images=images[:-1])
    print('wrote', path)

    out = os.path.join(root, 'res', 'package')
    os.makedirs(out, exist_ok=True)
    cache = {s: im for s, im in zip(SIZES, images)}
    for name, n in PACKAGE.items():
        if n not in cache:
            cache[n] = render(n)
        cache[n].save(os.path.join(out, name), format='PNG')
    print('wrote', len(PACKAGE), 'logos to', out)


if __name__ == '__main__':
    main()
