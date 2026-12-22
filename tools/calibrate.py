#!/usr/bin/env python3
"""Kalibratie van de paneelkleuren.

  calibrate.py show [--panel 13in3] [--port P]     kleurvlakken op het scherm zetten
  calibrate.py measure foto.jpg x0 y0 x1 y1 [--panel 13in3]
        meet de vlakken in een foto van het scherm; (x0,y0)-(x1,y1) = linksboven en
        rechtsonder van het beeldvlak in de foto, met het paneel zoals het van zichzelf
        staat (13,3": staand, 5,65": liggend)

Indeling: 4 kolommen x 2 rijen, de paneelkleuren in de volgorde van palettes.h, daarna
een schaakbord van zwart en wit (grijsreferentie). De uitkomst staat in het formaat
van firmware/src/palettes.h.
"""
import argparse
import sys

from epaper import PANELS, send

COLS, ROWS = 4, 2
MARGIN = 12   # witte rand tussen de vlakken


def patches(panel):
    return [name for _, _, name in panel.palette] + ["schaakbord"]


def build(panel):
    from PIL import Image

    w, h = panel.w, panel.h
    px = bytearray([1]) * (w * h)   # paletindex 1 = wit
    cw, ch = w // COLS, h // ROWS
    checker = len(panel.palette)
    for idx in range(len(patches(panel))):
        cx, cy = (idx % COLS) * cw, (idx // COLS) * ch
        for y in range(cy + MARGIN, cy + ch - MARGIN):
            row = y * w
            for x in range(cx + MARGIN, cx + cw - MARGIN):
                px[row + x] = ((x + y) & 1) if idx == checker else idx
    q = Image.frombytes("P", (w, h), bytes(px))
    return panel.pack(q, 0)


def measure(panel, path, x0, y0, x1, y1):
    from PIL import Image, ImageOps

    img = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
    sx, sy = (x1 - x0) / panel.w, (y1 - y0) / panel.h
    cw, ch = panel.w // COLS, panel.h // ROWS
    res = []
    for idx, name in enumerate(patches(panel)):
        cx, cy = (idx % COLS) * cw, (idx // COLS) * ch
        # middelste 50% van het vlak, om randen en schaduw te vermijden
        box = (int(x0 + (cx + cw * 0.25) * sx), int(y0 + (cy + ch * 0.25) * sy),
               int(x0 + (cx + cw * 0.75) * sx), int(y0 + (cy + ch * 0.75) * sy))
        rgb = img.crop(box).resize((1, 1), Image.Resampling.BOX).getpixel((0, 0))
        res.append(rgb)
        print(f"{name:11s} {rgb}  (vlak {box})")

    # Witbalans op het paneel-wit en uitrekken tussen zwart en wit, zoals bij de ACeP-meting.
    black, white = res[0], res[1]
    def norm(c):
        return tuple(max(0, min(255, round(235 * (v - b) / max(1, w_ - b)) + 20))
                     for v, b, w_ in zip(c, black, white))
    print("\nvoorstel voor palettes.h (witgebalanceerd, zwart ~20, wit ~255):")
    for (rgb, code, name), m in zip(panel.palette, res):
        r, g, b = norm(m)
        print(f"    {{{r}, {g}, {b}, {code}}},  // {name}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=("show", "measure"))
    ap.add_argument("args", nargs="*")
    ap.add_argument("--panel", choices=PANELS, default="13in3")
    ap.add_argument("--port")
    a = ap.parse_args()
    panel = PANELS[a.panel]
    if a.action == "show":
        sys.exit(0 if send(a.port, build(panel)) else 1)
    if len(a.args) != 5:
        ap.error("measure: foto.jpg x0 y0 x1 y1")
    measure(panel, a.args[0], *map(int, a.args[1:]))


if __name__ == "__main__":
    main()
