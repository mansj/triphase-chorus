#!/usr/bin/env python3
"""Generate app.ico for the Windows installer: three sine waves 120 degrees apart
(the triple-phase LFO) on a black rounded square. Requires Pillow."""
import math, os
from PIL import Image, ImageDraw

def render(size):
    S = size * 4   # supersample
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = S * 0.18
    d.rounded_rectangle([0, 0, S - 1, S - 1], radius=r, fill=(20, 20, 21, 255), outline=(90, 90, 92, 255), width=max(1, S // 64))
    cols = [(255, 58, 34, 255), (255, 150, 90, 255), (233, 233, 230, 255)]
    w = max(2, int(S * 0.055))
    for k, c in enumerate(cols):
        pts = []
        for i in range(101):
            x = S * 0.14 + (S * 0.72) * i / 100
            y = S * 0.5 - S * 0.22 * math.sin(2 * math.pi * (i / 100) * 1.25 + k * 2 * math.pi / 3)
            pts.append((x, y))
        d.line(pts, fill=c, width=w, joint="curve")
    return im.resize((size, size), Image.LANCZOS)

sizes = [16, 24, 32, 48, 64, 128, 256]
imgs = [render(s) for s in sizes]
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "app.ico")
imgs[-1].save(out, sizes=[(s, s) for s in sizes], append_images=imgs[:-1])
imgs[-1].save(os.path.join(os.path.dirname(out), "app_preview.png"))
print("wrote", out, os.path.getsize(out), "bytes")
