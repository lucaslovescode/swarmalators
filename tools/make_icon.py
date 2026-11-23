#!/usr/bin/env python3
"""Generate the app icon: a phase-wave ring of dots (hue = angle) on the app background.

Writes assets/icon.png (256 px, used for the window icon at runtime) and assets/icon.ico
(16-256 px, the Windows .exe resource). Requires Pillow. Run from anywhere:
    python3 tools/make_icon.py
"""
import colorsys
import math
import pathlib

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
SS = 1024                      # draw supersampled, then downscale
BG = (0x0B, 0x0D, 0x12, 255)   # palette bg
LINE = (0x23, 0x28, 0x38, 255)  # palette line


def hsl(h_deg, s, l):
    r, g, b = colorsys.hls_to_rgb(h_deg / 360.0, l, s)  # note: colorsys takes H, L, S
    return (round(r * 255), round(g * 255), round(b * 255), 255)


def draw(size):
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    k = size / 256.0
    d.rounded_rectangle([0, 0, size - 1, size - 1], radius=52 * k, fill=BG, outline=LINE, width=max(1, int(4 * k)))
    c = size / 2
    # three rings of dots, colored by angle like the phase-wave state (hsl(θ, 85%, 62%))
    for radius, count, dot in ((58, 16, 11), (80, 22, 11), (102, 28, 11)):
        for n in range(count):
            a = 2 * math.pi * n / count + radius * 0.02
            x, y = c + radius * k * math.cos(a), c + radius * k * math.sin(a)
            r = dot * k
            d.ellipse([x - r, y - r, x + r, y + r], fill=hsl(math.degrees(a) % 360, 0.85, 0.62))
    return img


big = draw(SS).resize((256, 256), Image.LANCZOS)
(ROOT / "assets").mkdir(exist_ok=True)
big.save(ROOT / "assets" / "icon.png")
big.save(ROOT / "assets" / "icon.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print("wrote assets/icon.png and assets/icon.ico")
