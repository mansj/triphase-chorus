#!/usr/bin/env python3
"""Draws assets/mpc_background.png: the MPC screen's background (1280 x 628 tab area), styled after the desktop
panel. White section bars above the three control columns (MODULATION, CHARACTER, LEVEL) and, in the fourth column,
the PROXI wordmark and the TRIPHASE CHORUS logotype, cut from site/panel@2x.png (rendered by the plugin's own panel
code). Needs Pillow.   python3 desktop/tools/make_mpc_background.py
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
W, H = 1280, 628
SLOT_X, SLOT_W = [23, 343, 663, 983], 278          # the SDK generator's 4 x 4 grid (tools/gen_ui.py)
BG = (11, 11, 12)                                   # the panel picture's black, so the cut-outs blend in
FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'   # the panel's own typeface (DejaVu, see desktop/FONT-LICENSE.txt)


def cut(panel, box, width):
    """A piece of the panel picture, scaled to width, with its dark background made transparent."""
    im = panel.crop(box)
    im = im.resize((width, round(im.height * width / im.width)), Image.LANCZOS).convert('RGBA')
    im.putalpha(im.convert('L').point(lambda v: max(0, min(255, (v - 40) * 3))))
    return im


def main():
    panel = Image.open(os.path.join(ROOT, 'site', 'panel@2x.png')).convert('RGB')
    im = Image.new('RGBA', (W, H), BG + (255,))
    d = ImageDraw.Draw(im)
    f = ImageFont.truetype(FONT, 19)
    # section bars, like the panel's MODULATION / CHARACTER headers (the Q-Link frames start at y = 35)
    for x, label in zip(SLOT_X[:3], ('MODULATION', 'CHARACTER', 'LEVEL')):
        d.rectangle((x, 6, x + SLOT_W, 30), fill=(232, 232, 228))
        tw = d.textlength(label, font=f)
        d.text((x + (SLOT_W - tw) / 2, 6), label, font=f, fill=(12, 12, 12), spacing=0)
    # fourth column: silver rule, wordmark, logotype, tagline
    x0 = SLOT_X[3]
    d.line((x0 - 22, 6, x0 - 22, H - 20), fill=(70, 70, 70), width=2)
    proxi = cut(panel, (84, 70, 340, 136), 170)
    im.alpha_composite(proxi, (x0 + (SLOT_W - proxi.width) // 2, 45))          # level with the first row
    tri = cut(panel, (1318, 392, 1716, 456), SLOT_W)
    y = 236
    im.alpha_composite(tri, (x0, y))
    chorus = cut(panel, (1572, 460, 1718, 490), 120)
    im.alpha_composite(chorus, (x0 + SLOT_W - chorus.width, y + tri.height + 10))
    tag = cut(panel, (1102, 394, 1300, 470), 170)
    im.alpha_composite(tag, (x0 + SLOT_W - tag.width, 497 + (107 - tag.height) // 2))   # level with the last row
    out = os.path.join(ROOT, 'assets', 'mpc_background.png')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    im.convert('RGB').save(out, optimize=True)
    print('wrote', os.path.relpath(out, ROOT))


if __name__ == '__main__':
    main()
