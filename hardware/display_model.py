# STEP-model van de Waveshare 5.65inch e-Paper Module (F): printplaat + paneel.
#
# Maten uit de officiële tekeningen (zie README.md, "Dimensions"):
#   - module-tekening: printplaat 138.5 x 100.5, gaten 2.5 van de randen, 8-pins header
#     met steek 2.54 op 3.0 van de rand, 41.36 van boven/onder
#   - paneelspecificatie p.5: glas 125.4 x 99.5 x 0.91, actief vlak 114.9 x 85.79,
#     5.25 van beide korte randen, 4.60 van de bovenrand (FPC-kant onder)
# AANNAMES (niet getekend, zelf nameten): printplaatdikte, tapedikte, gatdiameter,
# paneel gecentreerd op de printplaat.
#
# ACHTERKANT: Waveshare publiceert geen plaatsing of hoogtes. Posities zijn afgemeten
# op de productfoto van de achterkant (±1 mm), hoogtes zijn typische waarden voor de
# behuizingen. Bedoeld als ruimtereservering, niet als exacte weergave.
#
# Assenstelsel: x naar rechts, y omhoog (liggend, header links), z uit de voorkant;
# achterkant printplaat op z = 0.
#
# Draaien: freecad.cmd -c "exec(open('hardware/display_model.py').read())"

import os

import FreeCAD as App
import Import
import Part

V = App.Vector
HERE = os.path.join(os.getcwd(), "hardware")   # draaien vanuit de hoofdmap van de repo

# --- uit de tekeningen
PCB_W, PCB_H = 138.5, 100.5
HOLE_EDGE = 2.5
HDR_N, HDR_PITCH, HDR_EDGE = 8, 2.54, 3.0
GLASS_W, GLASS_H, GLASS_T = 125.4, 99.5, 0.91
AA_W, AA_H = 114.9, 85.79
AA_SIDE, AA_TOP = 5.25, 4.60

# --- aannames
PCB_T = 1.6
TAPE_T = 0.3
HOLE_D = 3.0
HDR_HOLE_D = 1.0

doc = App.newDocument("epaper")

pcb = Part.makeBox(PCB_W, PCB_H, PCB_T)
for x in (HOLE_EDGE, PCB_W - HOLE_EDGE):
    for y in (HOLE_EDGE, PCB_H - HOLE_EDGE):
        pcb = pcb.cut(Part.makeCylinder(HOLE_D / 2, PCB_T + 2, V(x, y, -1)))
y0 = (PCB_H - (HDR_N - 1) * HDR_PITCH) / 2
for i in range(HDR_N):
    pcb = pcb.cut(Part.makeCylinder(HDR_HOLE_D / 2, PCB_T + 2, V(HDR_EDGE, y0 + i * HDR_PITCH, -1)))

gx, gy = (PCB_W - GLASS_W) / 2, (PCB_H - GLASS_H) / 2
gz = PCB_T + TAPE_T
glass = Part.makeBox(GLASS_W, GLASS_H, GLASS_T, V(gx, gy, gz))

# actief beeldvlak als dun laagje bovenop het glas (handig om uit te lijnen)
ax, ay = gx + AA_SIDE, gy + GLASS_H - AA_TOP - AA_H
active = Part.makeBox(AA_W, AA_H, 0.01, V(ax, ay, gz + GLASS_T))

# --- achterkant: (naam, x0, x1, y0, y1, hoogte) in mm, x/y zoals de voorkant
# (header links), z negatief = achter de printplaat
BACK = [
    ("Conn_PH2_8pin", 129.8, 138.1, 41.9, 62.8, 6.0),    # JST PH2.0 zij-ingang, kabel naar rechts
    ("Conn_FPC_24pin", 54.0, 75.8, 22.9, 26.8, 2.0),     # FPC-connector voor het paneel
    ("IC_level_shifter", 94.3, 103.0, 24.2, 30.8, 1.2),  # TSSOP
    ("Parts_left", 91.0, 104.1, 33.5, 43.5, 1.2),        # MOSFET (SOT-23), weerstanden, condensatoren
    ("Inductor_L1", 61.4, 64.9, 40.2, 44.4, 3.0),        # vermogensspoel boost-converter
    ("Caps_top", 66.4, 76.2, 40.0, 44.5, 1.8),           # condensatoren 1206
    ("Parts_center", 61.9, 76.2, 28.6, 36.9, 1.0),       # weerstanden/condensatoren 0603
    ("Jumper_BS", 47.4, 50.0, 35.1, 37.3, 0.6),          # BS: 3- of 4-draads SPI
]
# Flexkabel van het paneel: om de onderrand gevouwen, op de achterkant naar de connector.
FPC_X0, FPC_X1, FPC_T = 49.6, 81.2, 0.3

objs = []
back = []
for name, x0, x1, y0, y1, h in BACK:
    back.append((name, Part.makeBox(x1 - x0, y1 - y0, h, V(x0, y0, -h))))
fpc_back = Part.makeBox(FPC_X1 - FPC_X0, 22.9, FPC_T, V(FPC_X0, 0, -FPC_T))
# bocht om de onderrand: halve ring van de achterkant naar de onderkant van het glas
r_out = (gz + FPC_T) / 2 + FPC_T / 2
ring = Part.makeCylinder(r_out, FPC_X1 - FPC_X0, V(FPC_X0, 0, gz / 2), V(1, 0, 0)).cut(
    Part.makeCylinder(r_out - FPC_T, FPC_X1 - FPC_X0, V(FPC_X0, 0, gz / 2), V(1, 0, 0)))
ring = ring.cut(Part.makeBox(FPC_X1 - FPC_X0 + 2, 2 * r_out + 2, 2 * r_out + 2,
                             V(FPC_X0 - 1, 0, gz / 2 - r_out - 1)))
back.append(("Panel_FPC", fpc_back.fuse(ring).removeSplitter()))

for name, shape in [("PCB", pcb), ("Panel_glass", glass), ("Active_area", active)] + back:
    o = doc.addObject("Part::Feature", name)
    o.Shape = shape
    objs.append(o)
doc.recompute()

step = os.path.join(HERE, "waveshare-5in65f-module.step")
Import.export(objs, step)
print("geschreven:", step)
print("actief vlak: x %.2f..%.2f, y %.2f..%.2f (vanaf linksonder printplaat)" % (ax, ax + AA_W, ay, ay + AA_H))
print("totale dikte voorkant: %.2f mm" % (gz + GLASS_T))
print("diepte achterkant: %.2f mm (hoogste onderdeel)" % max(h for *_, h in BACK))
