#!/usr/bin/env python3
"""Zet een foto om voor het paneel, als voorbeeld en/of meteen naar de lijst.

  convert.py foto.jpg --preview uit.png                 hoe het ongeveer wordt
  convert.py foto.jpg --send                            op de lijst zetten (USB)
  convert.py foto.jpg --panel 5in65 --rotation 90 --fit contain --send --port /dev/ttyUSB0
"""
import argparse
import sys

from epaper import PANELS, send


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image")
    ap.add_argument("--panel", choices=PANELS, default="13in3")
    ap.add_argument("--rotation", type=int, choices=(0, 90, 180, 270), default=0,
                    help="zoals 'Stand' in de webinterface")
    ap.add_argument("--fit", choices=("fill", "contain"), default="fill",
                    help="fill = bijsnijden, contain = hele foto met witte randen")
    ap.add_argument("--preview", help="PNG met het resultaat in de paneelkleuren")
    ap.add_argument("--send", action="store_true", help="naar de lijst sturen")
    ap.add_argument("--port", help="seriële poort (standaard: zoeken)")
    ap.add_argument("--saturation", type=float, default=1.5)
    ap.add_argument("--contrast", type=float, default=1.2)
    ap.add_argument("--brightness", type=float, default=1.0)
    ap.add_argument("--warmth", type=float, default=0.0, help="trekt het beeld naar rood (0 = neutraal)")
    a = ap.parse_args()

    panel = PANELS[a.panel]
    q = panel.convert(a.image, a.rotation, a.fit, a.saturation, a.contrast, a.brightness, a.warmth)
    if a.preview:
        panel.preview(q).save(a.preview)
        print("preview:", a.preview)
    if a.send:
        sys.exit(0 if send(a.port, panel.pack(q, a.rotation)) else 1)


if __name__ == "__main__":
    main()
