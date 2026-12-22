"""Omzetting van foto's naar het paneelformaat (4 bit/pixel), in Python.

Dezelfde stappen als de firmware (firmware/src/imaging.cpp), maar met Pillow. De
paneelkleuren komen uit firmware/src/palettes.h, zodat ze op één plek staan.

Panelen:
  13in3   13,3" Spectra 6, van zichzelf staand 1200x1600, 6 kleuren
  5in65   Waveshare 5,65" ACeP, van zichzelf liggend 600x448, 7 kleuren

Rotatie werkt zoals in de webinterface: het beeld dat je ziet (de "kijkrichting") wordt
0/90/180/270 graden gedraaid op het paneel gezet.
"""
import re
from pathlib import Path

from PIL import Image, ImageEnhance, ImageOps

_PALETTES_H = Path(__file__).resolve().parent.parent / "firmware" / "src" / "palettes.h"


def _read_palette(name):
    """Lijst van ((r, g, b), code, omschrijving) uit palettes.h."""
    text = _PALETTES_H.read_text(encoding="utf-8")
    block = re.search(name + r"\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not block:
        raise RuntimeError(f"{name} niet gevonden in {_PALETTES_H}")
    out = []
    for m in re.finditer(r"\{\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\s*\},\s*//\s*(\S+)", block.group(1)):
        r, g, b, code = map(int, m.groups()[:4])
        out.append(((r, g, b), code, m.group(5)))
    return out


class Panel:
    def __init__(self, name, w, h, palette):
        self.name, self.w, self.h = name, w, h
        self.palette = _read_palette(palette)
        self.frame_bytes = w * h // 2
        flat = [v for rgb, _, _ in self.palette for v in rgb]
        self._pimg = Image.new("P", (1, 1))
        self._pimg.putpalette(flat + flat[:3] * (256 - len(self.palette)))

    def view_size(self, rotation):
        return (self.h, self.w) if rotation in (90, 270) else (self.w, self.h)

    def convert(self, src, rotation=0, fit="fill", saturation=1.5, contrast=1.2,
                brightness=1.0, warmth=0.0, centering=(0.5, 0.35)):
        """src: pad, bestandsobject of PIL-beeld. Geeft een P-beeld in kijkrichting met
        paletindices (zie palette). fit: "fill" (bijsnijden) of "contain" (witte randen)."""
        img = src if isinstance(src, Image.Image) else Image.open(src)
        img = ImageOps.exif_transpose(img).convert("RGB")
        size = self.view_size(rotation)
        if fit == "contain":
            img = ImageOps.contain(img, size, Image.Resampling.LANCZOS)
        else:
            img = ImageOps.fit(img, size, Image.Resampling.LANCZOS, centering=centering)
        # Bewerken vóór de witte randen erbij komen: het contrast gaat uit van het gemiddelde
        # van alleen de foto, zoals in de firmware.
        img = ImageEnhance.Color(img).enhance(saturation)
        img = ImageEnhance.Contrast(img).enhance(contrast)
        img = ImageEnhance.Brightness(img).enhance(brightness)
        if warmth:
            r, g, b = img.split()
            r = r.point(lambda v: min(255, int(v * (1 + warmth))))
            b = b.point(lambda v: int(v * (1 - warmth / 2)))
            img = Image.merge("RGB", (r, g, b))
        if img.size == size:
            return img.quantize(palette=self._pimg, dither=Image.Dither.FLOYDSTEINBERG)
        # Contain: foto apart ditheren en midden op een wit vlak (paletindex 1) zetten.
        q = img.quantize(palette=self._pimg, dither=Image.Dither.FLOYDSTEINBERG)
        out = Image.new("P", size, 1)
        out.putpalette(q.getpalette())
        out.paste(q, ((size[0] - img.width) // 2, (size[1] - img.height) // 2))
        return out

    def pack(self, q, rotation=0):
        """P-beeld in kijkrichting -> ruwe framebytes voor het paneel (paneelcodes, 2 pixels
        per byte, hoge nibble eerst)."""
        native = q.rotate(-rotation, expand=True) if rotation else q
        if native.size != (self.w, self.h):
            raise ValueError(f"beeld is {native.size}, paneel wil {(self.w, self.h)}")
        codes = bytes(c for _, c, _ in self.palette) + bytes(256 - len(self.palette))
        px = native.tobytes().translate(codes)
        return bytes((a << 4) | b for a, b in zip(px[0::2], px[1::2]))

    def preview(self, q):
        """P-beeld -> RGB-beeld zoals het (ongeveer) op het paneel oogt."""
        return q.convert("RGB")


PANELS = {
    "13in3": Panel("13in3", 1200, 1600, "PALETTE_SPECTRA6"),
    "5in65": Panel("5in65", 600, 448, "PALETTE_ACEP7"),
}


def send(port, frame, timeout=180):
    """Stuur een frame naar de lijst ("IMG0" + frame) en wacht tot het scherm ververst is.

    port: seriële poort, of None om de eerste Espressif-poort te zoeken. Het testbeeld
    blijft 10 minuten staan; daarna gaat de lijst verder met foto's."""
    import glob
    import time

    import serial

    if port is None:
        ports = sorted(glob.glob("/dev/serial/by-id/*Espressif*")) + sorted(glob.glob("/dev/serial/by-id/*1a86*"))
        if not ports:
            raise SystemExit("geen fotolijst gevonden; geef de poort op met --port")
        port = ports[0]
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 1
    if "Espressif" not in port:
        # USB-serieelchip (oude lijst): DTR/RTS laag houden, anders reset het bordje bij openen.
        # De native USB van de ESP32-S3 juist niet aanraken: daar is dít het resetsignaal.
        s.dtr = s.rts = False
    s.open()
    with s:
        s.reset_input_buffer()
        s.write(b"IMG0")
        # Wachten tot de lijst "READY" zegt: ze kan nog met een foto bezig zijn, en wat dan
        # binnenkomt raakt deels verloren. Oudere firmware zegt niets; die krijgt na een
        # paar seconden stilte het beeld toch.
        t = time.time()
        ready = False
        while True:
            line = s.readline().decode(errors="replace").strip()
            if line == "READY":
                ready = True
                break
            if line:
                print("  lijst:", line)
                t = time.time()   # ze is nog bezig: blijven wachten
            elif time.time() - t > 2:
                print("  (geen READY: oudere firmware? beeld wordt in één keer verstuurd)")
                break
        if ready:
            # Blokken van 8 KB; na elk blok (behalve het laatste) wacht de lijst met "K".
            chunk = 8192
            for i in range(0, len(frame), chunk):
                s.write(frame[i:i + chunk])
                if i + chunk >= len(frame):
                    break
                t = time.time()
                while True:
                    line = s.readline().decode(errors="replace").strip()
                    if line == "K":
                        break
                    if line:
                        print("  lijst:", line)
                        if line.startswith("ERR"):
                            return False
                    elif time.time() - t > 10:
                        print(f"  geen bevestiging na {i + chunk} bytes")
                        return False
        else:
            s.write(frame)
        s.flush()
        t = time.time()
        received = False   # regels van een eerdere (wifi-)verversing negeren
        while time.time() - t < timeout:
            line = s.readline().decode(errors="replace").strip()
            if line:
                print("  lijst:", line)
            if line.startswith(("OK ontvangen", "ERR timeout")):
                received = True
            if received and line.startswith(("DONE", "ERR")):
                return line.startswith("DONE")
    print("  geen antwoord van de fotolijst (bezig met een foto? probeer het zo nog eens)")
    return False
