# Firmware

ESP32-S3 firmware for the e-paper photo frame (PlatformIO, Arduino-ESP32 3.x). One code
base, two builds: `ee02_13in3` (Seeed XIAO EE02 + 13.3" Spectra 6) and `s3_5in65`
(ESP32-S3 N16R8 + Waveshare 5.65" ACeP). Build and setup instructions are in the
[main README](../README.md).

## How the pieces fit together

```mermaid
flowchart LR
    phone([Phone / browser]) -- HTTP --> webui
    hass([Home Assistant]) -- MQTT --> ha
    main[main.cpp] --> webui --> settings[(settings<br/>NVS)]
    webui --> ha
    main --> photos -- HTTPS --> immich[(Immich)]
    photos --> imaging
    main --> screen --> imaging
    main --> panel -- SPI --> epaper[[e-paper panel]]
    board[board.h<br/>pins, panel, palette] -.- main
```

`board.h` picks the pins, panel size and palette for the build; `log` is used by all
modules. The web page and MQTT run in their own FreeRTOS task, so they keep answering
while the main loop downloads, converts or refreshes. The two tasks share the status
(and the JPEG shown on the page) under a mutex; requests from the page, the buttons and
MQTT become flags that the main loop picks up.

## Main loop

```mermaid
flowchart TD
    A([Power on / wake]) --> B[Load settings from NVS]
    B --> C{Complete?}
    C -- no --> S1
    C -- "yes, woken by KEY3" --> S1
    C -- "yes (timer, KEY1, KEY2)" --> F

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
    Q -- always on --> W["Wait for the next photo;<br/>web page and MQTT on the home network,<br/>KEY1/KEY2 new or previous photo, KEY3 setup,<br/>image settings: re-convert the same photo"] --> F
    Q -- low power --> Y["Stay awake until MQTT has sent the state<br/>and picked up waiting commands (max. 20 s)"] --> Z[Deep sleep until the next photo or a button] --> A

    F -- "no WiFi (first time)" --> S1
    F -- "no WiFi (again)" --> X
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
| `main.cpp` | Entry point and state machine: setup mode (own WiFi network + instructions on the screen), the fetch → show cycle, new/previous photo, re-converting after image-setting changes (at most once per 3 minutes), the buttons (also as wake-up source), always-on vs. low-power (deep sleep, waiting for MQTT first), the WiFi connection and host name, battery voltage, and serial commands (`NOW`; `PAG` for the demo page; `IMG0`, `READY`, then the raw frame in 8 KB blocks acknowledged with `K`). |
| `board.h` | Per-build constants: pins, panel size, buttons (KEY1–3 and their functions), battery, palette, board name. Selected by `-DBOARD_XIAO_EE02` or `-DBOARD_S3_DEVKIT_5IN65` in `platformio.ini`. |
| `palettes.h` | Panel colours as RGB plus the panel's colour code: the measured 7-colour ACeP palette and the (estimated) Spectra 6 palette. |
| `settings.h/.cpp` | The `Settings` struct (WiFi, host name, Immich, interval, rotation, fit, power mode, image tuning, MQTT, page password), stored in NVS. Also the choice lists shared by the page and Home Assistant, the setup network's password (generated once) and its name `Fotolijst-XXXX` (from the MAC address). |
| `webui.h/.cpp` | The web page (Dutch) in its own task: status with the current photo (the JPEG that was downloaded from Immich, kept in PSRAM), the settings form with show/hide buttons on secret fields (`renderPage` is kept apart from the network details, so `demoPage` can render it with made-up data for the README screenshot), *new / previous photo*, the optional page password (not needed through the setup network), and the setup network with a captive-portal DNS. `submitSettings` decides whether a change needs a restart, a re-convert or nothing, for the page and MQTT alike. Also: hold, never show again, the settings preview (the main task converts the photo at half size into a 4-bit BMP, served as `/preview.bmp`), update check/install, and `.bin` uploads written straight to the free OTA partition. |
| `schedule.h/.cpp` | The clock (NTP, POSIX time zone) and the schedule: seconds until the next photo for an interval or fixed times, quiet hours (also across midnight), retries; parsing `HH:MM` lists. Platform-independent enough for a host test. |
| `ota.h/.cpp` | Updates: asks the GitHub API for the latest release, compares versions, and installs `firmware-<build>.bin` with `HTTPUpdate` (following GitHub's redirect to its CDN, certificates checked with the built-in CA bundle). |
| `version.h` | `FW_VERSION`; the release workflow checks that the tag matches. |
| `ha.h/.cpp` | Home Assistant over MQTT (PubSubClient), run from the web task: one device-discovery message with buttons, sensors, the image and the settings; a retained state JSON; the photo as a retained JPEG (with a hand-built PUBLISH header, since PubSubClient can't send over 64 KB); incoming commands and settings, cleared once handled. Resolves `.local` broker names over mDNS. |
| `screen.h/.cpp` | Text screens drawn straight into the frame with Adafruit GFX fonts: the setup instructions with two QR codes (join the network, open the page), error messages, and the overlay on photos (caption bottom left, battery notice bottom right; accents folded to ASCII for the GFX fonts). |
| `photos.h/.cpp` | Talks to Immich: picks candidates from one or more albums (found by name among own and shared albums, picked in proportion to their size), favourites or people (`/api/search/random` with `isFavorite`/`personIds`), or today's memories (`/api/memories`, falling back to the albums); asks `/api/faces` where the faces are to aim the crop; keeps a "never show again" list in NVS and can remove a photo from the album; builds the caption (date, place from EXIF). Gets album candidates from `/api/search/random` (falls back to the album's asset list on older Immich versions), prefers photos it hasn't shown recently (list kept in RTC memory across deep sleep, also used for *previous photo*) and that match the frame's orientation, downloads `/api/assets/{id}/thumbnail?size=preview`, and runs it through `imaging` (`renderJpeg`, also used to re-convert). HTTPS uses the built-in CA bundle. Rejects WebP previews with a clear message. |
| `imaging.h/.cpp` | The image pipeline, platform-independent so it also builds on a PC. Decodes the JPEG with JPEGDEC (scaled down while decoding when possible), then in one streaming pass per row, in integer arithmetic: crops (fill) or letterboxes in white (contain), resizes by area averaging, applies saturation (Pillow's formula) and contrast/brightness/warmth (one lookup table per channel), and Floyd–Steinberg-dithers against the panel palette. Writes into the packed 4-bit frame in any of four rotations. |
| `red_jpeg.h` | A tiny solid-red JPEG. `imaging` decodes it once per scale to find out whether JPEGDEC swaps red and blue on that code path. |
| `panel.h` | Common panel interface: `begin()`, `show(frame)` (refresh, then sleep) and `clear()` (all white, against ghosting). |
| `panel_t133a01.cpp` | Driver for the 13.3" Spectra 6 (T133A01): panel power, reset, the init sequence from Seeed_GFX2 (MIT), and the two controllers (CS for the left 600 columns, CS2 for the right). |
| `panel_5in65.cpp`, `epd5in65f.h/.cpp` | The 5.65" ACeP: `panel` wrapper and the driver (init sequence from Waveshare's reference driver, BUSY timeouts, deep sleep). `epd5in65f` keeps the `Options` used for the register experiments in the main README. |
| `log.h/.cpp` | `logf()`: printf-style logging, plus the port serial commands arrive on. The XIAO uses its native USB; the dev board logs to the COM port and its native USB port and accepts commands on both. `commandRead()` reads blocks at once, because `Stream::readBytes` reads byte by byte and is too slow for the native USB. |

### Other

| File | What it does |
|---|---|
| `platformio.ini` | The two builds. Both: `-O2` (the platform defaults to `-O0`), octal PSRAM, 16 MB flash, and the flags that keep JPEGDEC on its plain C path (its S3 SIMD code needs esp-dsp headers that aren't on the include path). The EE02 uses the `XIAO_ESP32S3_Plus` variant and USB-CDC on boot. |
| `test/host/imaging_test.cpp` | Runs `imaging` on a PC: decodes a JPEG, writes a preview (PPM) and the raw frame, for either palette, rotation and fit. |
| `test/host/schedule_test.cpp` | Tests `schedule` on a PC with a fake clock: intervals, quiet hours across midnight, fixed times, the switch to summer time, parsing. `test/host/stub/Arduino.h` stands in for the Arduino core. |
| `test/host/build.sh` | Builds and runs both tests with `g++` (the imaging test against the JPEGDEC sources PlatformIO downloaded; `pio pkg install` first). |

## Memory use (13.3")

| What | Where | Size |
|---|---|---|
| Downloaded JPEG (kept afterwards for the web page) | PSRAM | ~0.2–0.5 MB |
| Decoded photo (1440×1920 RGB565) | PSRAM | 5.5 MB |
| Dithering error rows, resize and lookup tables | internal RAM | ~28 KB |
| Frame for the panel | PSRAM | 960 KB |
| Settings preview, only while making one (half-size decode, frame and BMP) | PSRAM | ~1.9 MB |

The previous JPEG is freed before a new download, because the decoded photo, the new
JPEG and the frame together nearly fill the 8 MB of PSRAM.
