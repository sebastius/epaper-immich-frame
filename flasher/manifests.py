"""Schrijft de ESP Web Tools-manifesten voor de webflasher (gebruikt door de release-workflow).

Losse delen op hun eigen adres, zodat de instellingen (NVS, 0x9000) bij een gewone update
blijven staan; alleen bij "wissen" in de flasher gaan ze weg.
"""
import json
import sys

BOARDS = {
    "ee02_13in3": 'XIAO EE02 + 13,3" Spectra 6',
    "s3_5in65": 'ESP32-S3 devkit + 5,65" ACeP',
}
PARTS = [("bootloader.bin", 0x0), ("partitions.bin", 0x8000), ("boot_app0.bin", 0xE000),
         ("firmware.bin", 0x10000)]

version, out = sys.argv[1], sys.argv[2]
for env, name in BOARDS.items():
    manifest = {
        "name": f"Fotolijst ({name})",
        "version": version,
        "new_install_prompt_erase": True,
        "builds": [{
            "chipFamily": "ESP32-S3",
            "parts": [{"path": f"{env}/{f}", "offset": o} for f, o in PARTS],
        }],
    }
    with open(f"{out}/manifest-{env}.json", "w") as f:
        json.dump(manifest, f, indent=2)
