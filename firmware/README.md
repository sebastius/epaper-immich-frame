# Firmware

ESP32-S3 firmware for the e-paper photo frame (PlatformIO, Arduino-ESP32 3.x). One code
base, two builds: `ee02_13in3` (Seeed XIAO EE02 + 13.3" Spectra 6) and `s3_5in65`
(ESP32-S3 N16R8 + Waveshare 5.65" ACeP). Build and setup instructions are in the
[main README](../README.md).

## How the pieces fit together

```mermaid
flowchart LR
    phone([Phone / browser]) -- HTTP --> webui
    main[main.cpp] --> webui --> settings[(settings<br/>NVS)]
    main --> photos -- HTTPS --> immich[(Immich)]
    photos --> imaging
    main --> screen --> imaging
    main --> panel -- SPI --> epaper[[e-paper panel]]
    board[board.h<br/>pins, panel, palette] -.- main
```

`board.h` picks the pins, panel size and palette for the build; `log` is used by all
modules. The web page runs in its own FreeRTOS task, so it keeps answering while the
main loop downloads, converts or refreshes. The two share the status (and the JPEG shown
on the page) under a mutex.

## Main loop

```mermaid
flowchart TD
    A([Power on / wake]) --> B[Load settings from NVS]
    B --> C{Complete?}
    C -- no --> S1
    C -- "yes, woken by a button" --> S1
    C -- yes --> F

    S1["Setup mode: own WiFi network Fotolijst-XXXX,<br/>instructions + QR codes on the screen"] --> S2{Saved on the web page?}
    S2 -- yes --> R[Restart with the new settings] --> A
    S2 -- "no, 10 min passed<br/>(only if already set up)" --> F

    F[Connect to WiFi] --> G[Find album by name]
    G --> H["Get 40 random candidates<br/>(/api/search/random)"]
    H --> I[Sort: not shown recently and matching orientation first]
    I --> J[Download preview JPEG]
    J --> K{Usable?}
    K -- "wrong orientation<br/>(max. 6 downloads)" --> J
    K -- yes --> D[Decode, crop or fit, colour, dither]
    D --> P[Refresh panel]
    P --> Q{Power mode}
    Q -- always on --> W["Wait for the next photo;<br/>web page on the home network,<br/>button opens setup"] --> F
    Q -- low power --> Z[Deep sleep until the next photo or a button] --> A

    F -- no WiFi --> S1
    G -- not found --> X
    K -- "WebP or broken" --> X
    X["Keep the current photo<br/>(or show the error), retry in 5 min"] --> Q

    classDef err fill:#fde2e1,stroke:#c0392b,color:#000
    classDef ok fill:#e3f1e6,stroke:#2e7d32,color:#000
    class X err
    class P ok
```

## Files

### `src/`

| File | What it does |
|---|---|
| `main.cpp` | Entry point and state machine: setup mode (own WiFi network + instructions on the screen), the fetch → show cycle, always-on vs. low-power (deep sleep with timer and button wake-up), the WiFi connection, battery voltage, and serial commands (`NOW`, `IMG0` + raw frame). |
| `board.h` | Per-build constants: pins, panel size, buttons, battery, palette, board name. Selected by `-DBOARD_XIAO_EE02` or `-DBOARD_S3_DEVKIT_5IN65` in `platformio.ini`. |
| `palettes.h` | Panel colours as RGB plus the panel's colour code: the measured 7-colour ACeP palette and the (estimated) Spectra 6 palette. |
| `settings.h/.cpp` | The `Settings` struct (WiFi, Immich, interval, rotation, fit, power mode, image tuning), stored in NVS. Also generates the setup network's password once and the network name `Fotolijst-XXXX` (from the MAC address). |
| `webui.h/.cpp` | The web page (Dutch) in its own task: status with the current photo (the JPEG that was downloaded from Immich, kept in PSRAM), the settings form with show/hide buttons on secret fields, *new photo now*, and the setup network with a captive-portal DNS. |
| `screen.h/.cpp` | Text screens drawn straight into the frame with Adafruit GFX fonts: the setup instructions with two QR codes (join the network, open the page) and error messages. |
| `photos.h/.cpp` | Talks to Immich: finds the album by name (own and shared albums), gets candidates from `/api/search/random` (falls back to the album's asset list on older Immich versions), prefers photos it hasn't shown recently (list kept in RTC memory across deep sleep) and that match the frame's orientation, downloads `/api/assets/{id}/thumbnail?size=preview`, and runs it through `imaging`. HTTPS uses the built-in CA bundle. Rejects WebP previews with a clear message. |
| `imaging.h/.cpp` | The image pipeline, platform-independent so it also builds on a PC. Decodes the JPEG with JPEGDEC (scaled down while decoding when possible), then in one streaming pass per row: crops (fill) or letterboxes in white (contain), resizes by area averaging, applies saturation/contrast/brightness/warmth with Pillow's formulas, and Floyd–Steinberg-dithers against the panel palette. Writes into the packed 4-bit frame in any of four rotations. |
| `red_jpeg.h` | A tiny solid-red JPEG. `imaging` decodes it once per scale to find out whether JPEGDEC swaps red and blue on that code path. |
| `panel.h` | Common panel interface: `begin()` and `show(frame)` (refresh, then sleep). |
| `panel_t133a01.cpp` | Driver for the 13.3" Spectra 6 (T133A01): panel power, reset, the init sequence from Seeed_GFX2 (MIT), and the two controllers (CS for the left 600 columns, CS2 for the right). |
| `panel_5in65.cpp`, `epd5in65f.h/.cpp` | The 5.65" ACeP: `panel` wrapper and the driver (init sequence from Waveshare's reference driver, BUSY timeouts, deep sleep). `epd5in65f` keeps the `Options` used for the register experiments in the main README. |
| `log.h/.cpp` | `logf()`: printf-style logging to the serial port. |

### Other

| File | What it does |
|---|---|
| `platformio.ini` | The two builds. Both: octal PSRAM, 16 MB flash, and the flags that keep JPEGDEC on its plain C path (its S3 SIMD code needs esp-dsp headers that aren't on the include path). The EE02 uses the `XIAO_ESP32S3_Plus` variant and USB-CDC on boot. |
| `test/host/imaging_test.cpp` | Runs `imaging` on a PC: decodes a JPEG, writes a preview (PPM) and the raw frame, for either palette, rotation and fit. |
| `test/host/build.sh` | Builds that test with `g++` against the JPEGDEC sources PlatformIO downloaded (`pio pkg install` first). |

## Memory use (13.3")

| What | Where | Size |
|---|---|---|
| Downloaded JPEG (kept afterwards for the web page) | PSRAM | ~0.2–0.5 MB |
| Decoded photo (1440×1920 RGB565) | PSRAM | 5.5 MB |
| Dithering error rows, resize tables | internal RAM | ~45 KB |
| Frame for the panel | PSRAM | 960 KB |

The previous JPEG is freed before a new download, because the decoded photo, the new
JPEG and the frame together nearly fill the 8 MB of PSRAM.
