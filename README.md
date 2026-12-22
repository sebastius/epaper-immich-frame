# epaper-immich-frame

A self-updating photo frame: an **ESP32-S3** and a colour e-paper panel show a random
photo from an album in your own [Immich](https://immich.app) server. No extra server
needed: the ESP32 downloads, crops, colour-corrects and dithers the photo itself. You
set it up from your phone: the frame opens its own WiFi network and shows the
instructions on its screen. Optionally it shows up in **Home Assistant** (MQTT), with
buttons, sensors, the current photo and the settings.

Also: photos from one or more albums, your favourites, certain people or "on this day";
cropping that keeps faces in the picture; a schedule with quiet hours or fixed times; an
optional caption (date and place); holding a photo; "never show again"; a preview of the
image settings on the web page; and updates over WiFi from GitHub releases, plus a
[web flasher](https://sebastius.github.io/epaper-immich-frame/) for the first install.

One firmware supports two builds:

| Build | Board | Panel |
|---|---|---|
| `ee02_13in3` (default) | Seeed [XIAO ePaper DIY Kit EE02](https://www.seeedstudio.com/XIAO-ePaper-DIY-Kit-EE02-for-13-3-Spectratm-6-E-Ink.html) (XIAO ESP32-S3 Plus) | [13.3" Spectra 6](https://www.seeedstudio.com/13-3inch-Six-Color-eInk-ePaper-Display-with-1200x1600-Pixels-p-6569.html), 1200×1600, 6 colours |
| `s3_5in65` | ESP32-S3 dev board, N16R8 | Waveshare 5.65" ACeP (F), 600×448, 7 colours |

> **Written by AI.** All code and this documentation were written by an
> AI coding assistant, directed and tested on real hardware by a human. It works on the
> author's frame; review before you rely on it.

## How it works

```mermaid
flowchart LR
    immich[(Immich album)] -- "HTTPS + API key" --> esp
    subgraph esp [ESP32-S3]
        direction TB
        d1[Download preview JPEG] --> d2[Decode] --> d3[Crop or fit, resize, rotate] --> d4[Colour and dither to the panel's colours]
    end
    esp -- SPI --> panel[[e-paper panel]]
    phone([Phone or laptop]) -- "web page: settings, current photo" --> esp
    esp <-- "MQTT (optional)" --> hass([Home Assistant])
```

1. The ESP32 picks a random photo from an Immich album (`/api/search/random`, skipping
   the last 30 it showed, preferring photos in the frame's orientation) and downloads
   Immich's **preview** JPEG (1440 px by default).
2. It decodes the JPEG straight into PSRAM (at ½, ¼ or ⅛ scale when the photo is much
   bigger than the panel), then crops it to fill the screen (biased towards the top, so
   heads stay in frame) or fits it whole with white borders.
3. In a single streaming pass it resizes, boosts saturation/contrast and dithers
   (Floyd–Steinberg) against the **measured** colours of the panel. E-paper colours are
   much duller than pure RGB, and dithering against the real ones gives noticeably more
   faithful results.
4. It refreshes the panel and waits until the next photo, or sleeps (battery mode).

On the 13.3" panel (1440×1920 preview → 1200×1600) decoding takes 1.5 s and converting
4 s; a whole update including WiFi and HTTPS takes about 12 s, plus 30 s for the panel
refresh. (The 5.65" build should be faster still; not re-measured since the speed-ups.)

Certificates are verified with the built-in CA bundle.

## Setting it up

1. **Immich.** Create an album, e.g. **Fotolijst**, and add the photos you want on the
   frame. Make an API key (*Account Settings → API Keys*) with `album.read`,
   `asset.read` and `asset.view`. Optional extras: `face.read` (crop around faces),
   `person.read` (photos of certain people), `memory.read` (on this day) and
   `albumAsset.delete` (*never show again* also removes the photo from the album). Leave *Administration → Image Settings → Preview* on
   **JPEG** (the default); WebP previews can't be decoded on the ESP32.
2. **Flash** the firmware with the [web flasher](https://sebastius.github.io/epaper-immich-frame/)
   (Chrome or Edge) or PlatformIO (see below), and power the frame.
3. The screen shows the frame's own WiFi network **Fotolijst-XXXX**, its password, and two
   QR codes. Join that network (scan the first QR code) and open **http://192.168.4.1**
   (or scan the second one). Phones often open the page by themselves; if that small
   window misbehaves, close it and use the normal browser.
4. Fill in your WiFi network, the Immich address, API key and album, and press **Opslaan**
   (save). The frame restarts, joins your WiFi and shows the first photo about a minute
   later. If it can't connect, the instructions come back on the screen.

The setup screen also appears when the frame can't reach your WiFi and when you press
KEY3 on the EE02. After a WiFi failure it shows the instructions and its own network once
(for 10 minutes); after that it keeps retrying every 5 minutes without refreshing the
screen, so a long outage doesn't drain the battery.

### Buttons (EE02)

| Button | |
|---|---|
| **KEY1** | new photo |
| **KEY2** | previous photo (press again to go further back, up to 30; the history is lost on a restart) |
| **KEY3** | setup: own WiFi network and instructions for 10 minutes |
| RESET | restarts the frame, which then fetches a new photo |

The slide switch connects the battery. In low-power mode the buttons also wake the frame.

### The web page

<img src="docs/webui.png" alt="The frame's web page" width="380" align="right">

The screenshot shows the page with made-up data (the firmware renders it with serial
command `PAG`, so no real settings end up in the picture); the photo is Vermeer's
*The Milkmaid* (Rijksmuseum, public domain).

| Section | Settings |
|---|---|
| Status | WiFi, IP address and `name.local` link, MAC, last result, warnings (e.g. a missing API permission), battery, clock, next photo, what the frame is busy with, the photo on the screen (name, date, link to Immich), **Nu een nieuwe foto** / **Vorige foto** / **Vasthouden** / **Nooit meer tonen** (new / previous / hold / never show again) |
| Wifi | network (with a list of networks it sees; 2.4 GHz only), password, host name on the network (default `fotolijst`) |
| Immich | address, API key, source (albums, favourites, people, on this day), album names or ids (comma-separated; shared albums work too), people's names |
| Lijstje (frame) | orientation (portrait/landscape, both also 180° turned), crop or fit with white borders, prefer photos in the frame's orientation, power mode (EE02) |
| Rooster (schedule) | every interval (10 min to daily) or at fixed times of day; quiet hours (no refreshes); time zone (POSIX, default Netherlands/Belgium) |
| Home Assistant (MQTT) | broker, port, user, password, connection status |
| Toegang (access) | optional password for the page |
| Beeld (image) | saturation, contrast, brightness, warmth, keep faces in view, caption (none, date, date and place), **Standaardwaarden** (fill in the defaults) and **Voorbeeld**: the photo on the screen converted with the values in the form, without saving |
| Onderhoud (maintenance) | a daily all-white refresh against ghosting, low-battery notice on the screen (EE02), updates from GitHub: don't look, notify, or install by itself |
| Firmware | version, newest release, **Nu zoeken** (check now), install, or upload a `.bin` |

Secret fields have an eye button to show what's stored. Without a page password anyone
on your network can read them; with one, the browser asks for user `fotolijst` and that
password. It's HTTP Basic auth without HTTPS, so it keeps out housemates, not someone
sniffing the network. Through the frame's own WiFi network no password is needed, so
KEY3 always gets you back in.

The page keeps working while the frame downloads or refreshes; it reloads itself until
the frame is done. Changing only image or frame settings doesn't restart the frame: it
re-converts the photo on the screen, at most once every 3 minutes (the panel maker's
advice). Changing WiFi, Immich, MQTT, the host name or the power mode restarts it.

### Photos, schedule and extras

- **Sources.** Several albums are picked from in proportion to their size. *On this day*
  uses Immich's memories and falls back to the albums when there are none for today.
- **Faces.** When cropping, the frame asks Immich where the faces are and centres the crop
  on them (otherwise it crops a bit above the middle). Needs `face.read`; without it the
  page says so once and the frame crops as before.
- **Schedule.** The clock comes from NTP. With quiet hours set, a photo that would fall
  inside them waits until they end; fixed times inside quiet hours are skipped.
- **Hold** keeps the photo until you let go; the buttons still work. In low-power mode the
  frame then only wakes for the buttons (and once a day).
- **Never show again** remembers the photo on the frame (last 60) and, with source
  *albums* and `albumAsset.delete`, removes it from the album so other frames skip it too.
- **Caption and battery notice** are drawn in a small white box in the bottom corners.
  The battery percentage is a rough Li-ion estimate from the voltage.
- **Updates.** Once a day the frame looks at the latest
  [GitHub release](https://github.com/sebastius/epaper-immich-frame/releases); depending on
  the setting it tells you (page and Home Assistant) or installs it. Settings survive
  updates. Uploading a `.bin` on the page works too.

In "always on" mode the page stays reachable on your home network at the frame's IP
address or **http://fotolijst.local** (or the host name you chose).

### Home Assistant

Fill in your MQTT broker on the web page (an IP address or a name your router's DNS
knows; `.local` names only work if the broker announces itself over mDNS). The frame
then appears by itself under *Settings → Devices & services → MQTT* under its host name (e.g. **fotolijst**)
(MQTT discovery, prefix `homeassistant`):

| Kind | Entities |
|---|---|
| Buttons | New photo, previous photo, never show again, check for updates |
| Switch | hold the photo |
| Sensors | photo (name, date), last result, busy with, next photo, battery (% and voltage), WiFi signal, IP address |
| Image | the photo on the screen |
| Update | firmware version; *Install* fetches the new release from GitHub |
| Settings | saturation, contrast, brightness, warmth; orientation, crop or fit, interval, schedule mode, fixed times, quiet hours; source, albums, people; faces, caption; daily white refresh, battery notice, update mode; prefer matching orientation |

Topics live under `fotolijst/<host name>/`. Commands are retained, so in low-power mode
they wait at the broker until the frame wakes up; the frame clears them once handled.
In low-power mode the frame stays awake up to 20 s after a photo to send its state and
pick up waiting commands, and the entities keep their last values instead of going
unavailable.

Mosquitto 2.x only listens on localhost unless its config has a `listener 1883` line
(with `allow_anonymous false` and a `password_file`); give the frame its own user.

### Power modes (EE02)

| Mode | |
|---|---|
| **Always on** (USB power) | Stays awake between photos; the web page is always reachable. |
| **Low power** (battery) | Deep sleep between photos. The buttons wake it (KEY3 opens the setup network for 10 minutes); the web page is only reachable that way. |

The frame can't tell a USB charger from a battery, so you pick the mode on the web page.

## Hardware

### Seeed XIAO EE02 + 13.3" Spectra 6

Plug the panel's flat cable into the EE02 and the board into USB-C. Nothing to wire.
The firmware uses the pins from Seeed's Seeed_GFX2 library and the EE02 schematic:

| Signal | GPIO |
|---|---|
| SCK / MOSI | 7 / 9 |
| CS (left half) / CS2 (right half) | 44 / 41 |
| DC / RST / BUSY | 10 / 38 / 4 |
| Panel power enable | 43 |
| Battery ADC / ADC enable | 1 / 6 |
| Buttons KEY1 / KEY2 / KEY3 | 2 / 3 / 5 |

The panel (T133A01) is natively portrait and has two controllers, one per half (600
columns each). A refresh takes about 30 s; don't refresh more often than every 3 minutes.

### ESP32-S3 N16R8 + Waveshare 5.65"

| Part | Notes |
|---|---|
| ESP32-S3 dev board, **N16R8** | 16 MB flash, 8 MB octal PSRAM; e.g. an ESP32-S3-DevKitC-1 clone with two USB-C ports |
| Waveshare 5.65inch e-Paper Module (F) | 600×448, black/white/green/blue/red/yellow/orange |

| Display | ESP32-S3 |
|---|---|
| VCC | **3V3** (not 5V: the module takes its logic level from VCC) |
| GND | GND |
| DIN | GPIO 11 |
| CLK | GPIO 12 |
| CS | GPIO 10 |
| DC | GPIO 9 |
| RST | GPIO 8 |
| BUSY | GPIO 7 |

DIN/CLK/CS are the S3's native FSPI pins. Avoid GPIO 26–32 (flash), 35–37 (octal
PSRAM), 0/3/45/46 (strapping), 19/20 (USB) and 43/44 (UART). Flash and log through the
**COM** (UART) port.

#### Dimensions

Official drawings from Waveshare:

- [Module outline](https://www.waveshare.com/img/devkit/LCD/5.65inch-e-Paper-Module-F/5.65inch-e-Paper-Module-F-details-size.jpg)
  (PCB with panel, mounting holes, pin header)
- [Panel specification (PDF)](https://files.waveshare.com/upload/7/7a/5.65inch_e-Paper_%28F%29_Sepecification.pdf),
  page 5: mechanical drawing of the bare panel, including the FPC
- [Product page](https://www.waveshare.com/5.65inch-e-paper-module-f.htm) and
  [wiki](https://www.waveshare.com/wiki/5.65inch_e-Paper_Module_(F)_Manual)

| | mm |
|---|---|
| Module (PCB) | 138.5 × 100.5 |
| Mounting holes | 4, centres 2.5 from the PCB edges (so 133.5 × 95.5 apart) |
| Pin header | 8 pins, 2.54 pitch, 3.0 from the edge, centred on the short side |
| Panel glass | 125.4 × 99.5 × 0.91 |
| Active area | 114.9 × 85.8 (600 × 448 px, 0.1915 pitch) |

Waveshare publishes no 3D model. [`hardware/waveshare-5in65f-module.step`](hardware/waveshare-5in65f-module.step)
is one built from the drawings above (opens in Fusion, FreeCAD, Onshape, …): PCB with
mounting and header holes, panel glass, the active area as a thin separate body for
alignment, and the back-side parts. Origin is the PCB's bottom-left back corner,
landscape with the header on the left, front facing +Z (glass front at 2.81 mm).

The back side (PH2.0 connector, FPC connector, level shifter, boost inductor, small
parts, and the panel's flex cable folded around the bottom edge) is placed from
Waveshare's product photo (±1 mm) with typical package heights. The deepest part is the
PH2.0 connector at 6 mm behind the PCB. Treat these as keep-out volumes, not exact parts.
**Assumed, not from the drawings:** PCB 1.6 mm, 0.3 mm tape under the glass, 3.0 mm
mounting holes, glass centred on the PCB.
Generated by [`hardware/display_model.py`](hardware/display_model.py).


## Firmware

Built with [PlatformIO](https://platformio.org) on Arduino-ESP32 3.x. See
[`firmware/README.md`](firmware/README.md) for what each source file does.

```sh
cd firmware
pio run -e ee02_13in3 -t upload     # XIAO EE02 + 13.3"
pio run -e s3_5in65 -t upload       # ESP32-S3 + 5.65" (COM port)
```

Settings live in the ESP32's flash (NVS) and survive reflashing.

**Releases.** Bump `FW_VERSION` in `firmware/src/version.h` and push a tag `v<version>`.
The workflow in `.github/workflows/release.yml` builds both variants, attaches
`firmware-<build>.bin` to the release (the frames update from there) and publishes the
web flasher (`flasher/`) to GitHub Pages. The flasher writes the bootloader, partition
table and app at their own addresses, so settings stay unless you choose to erase.

### Serial

115200 baud, on the XIAO's USB-C port, or the dev board's COM port or native USB port
(both carry the log and accept commands). `NOW` fetches a new photo immediately, `PAG`
prints the web page filled with made-up data, and `IMG0` shows a test image (see Tools).
The log never prints the WiFi password or API key.

## Status

| | |
|---|---|
| ✅ | 13.3" panel, setup screen, web page (incl. page password and re-converting), Immich fetch, portrait orientation, buttons, previous photo, Home Assistant over MQTT (tested) |
| ✅ | 13.3" colours: the Spectra 6 palette in `firmware/src/palettes.h` is an estimate, not measured, but compares well with the same photo on a phone |
| ✅ | The `s3_5in65` build on the old 5.65" frame, including Home Assistant; the tools on both panels |
| ✅ | Schedule logic (host test incl. daylight saving), settings preview, update check against GitHub (both frames) |
| ⚠️ | Not yet tested on hardware: installing an update from a release (needs a first release), the web flasher, faces (needs `face.read`), sources other than albums, caption |
| ⚠️ | Not yet tested on hardware: low-power mode, battery voltage (the 1:2 divider is an assumption) |

## Tools

Python versions of the conversion and a few helpers, for either panel (`--panel 13in3`,
the default, or `5in65`). They read the panel colours from
[`firmware/src/palettes.h`](firmware/src/palettes.h), so there is one place to change them.

```sh
python3 tools/convert.py photo.jpg --preview out.png             # preview the conversion
python3 tools/convert.py photo.jpg --rotation 90 --fit contain --send   # show it on the frame
python3 tools/calibrate.py show                                  # colour patches on the frame
python3 tools/calibrate.py measure phone.jpg x0 y0 x1 y1         # measure them in a photo
```

`--send` finds the frame on USB by itself (or pass `--port`; with two frames connected,
do), sends `IMG0`, waits for the frame's `READY` and then sends the raw frame in 8 KB
blocks, each acknowledged with `K` (the ESP32-S3's native USB drops data instead of
holding the PC back when its buffer is full). 960 KB take about 3.5 s. A test image stays up for 10 minutes, then
the frame carries on with photos. `calibrate.py measure` prints a proposal in the format
of `palettes.h`, white-balanced on the panel white.

`firmware/test/host/` builds the ESP32 image pipeline on a PC (`test/host/build.sh`, after
`pio pkg install`). `imaging_test in.jpg out.ppm out.bin [acep|spectra] [rotation]
[fill|contain]` writes a preview and the raw frame; `tools/epaper.py` gives nearly the
same result (on average within about 1/255 after blurring).

## Notes and lessons learned

- **Colours (5.65").** The ACeP palette in
  [`firmware/src/palettes.h`](firmware/src/palettes.h) was measured from a phone
  photo of the calibration patches, white-balanced on the panel white. Black on this
  panel is a slightly bluish dark grey; contrast is about 12:1.
- **Things that do *not* improve the 5.65" image** (all measured): forcing another
  temperature/LUT, lowering the PLL frame rate (the OTP LUT overrides it), refreshing
  2–3 times, pre-clearing to black. Pre-clearing with the "clean" colour makes it worse.
  The panel always picks the same waveform at room temperature (11.4 s refresh).
- **Purple border.** The thin purple line around the active area is part of the panel;
  none of the eight border settings (register 0x50) change it.
- **Optimisation.** This PlatformIO platform compiles with no `-O` flag, i.e. `-O0`, which
  made decoding and converting almost three times slower; `platformio.ini` adds `-O2`. The
  conversion loop also works in integers (lookup tables for contrast/brightness/warmth,
  Floyd–Steinberg errors in sixteenths), which is much faster than float on the ESP32.
- **Large MQTT messages.** PubSubClient computes the packet length in 16 bits, so it can't
  send anything over 64 KB; the photo is sent with a hand-built PUBLISH header.
- **JPEGDEC channel order.** Depending on the internal code path (plain C, SSE on a PC,
  ESP32-S3 SIMD) the decoder's output has red and blue swapped or not. The firmware decodes a
  tiny red JPEG at each scale once to find out.
- **Spectra 6.** Seeed's driver for the 13.3" panel and the EE02 schematic were the
  source for the init sequence and pins; the panel's two controllers each take half of
  every row.
- **History.** The first version ran on a Raspberry Pi Pico W, which is too small to
  decode photos and needed a separate conversion server. MicroPython (Waveshare's own
  driver) hung on BUSY on that board; C++ worked.

Code comments, log messages and the web page are in Dutch.

## License

Public domain, see [LICENSE](LICENSE) ([The Unlicense](https://unlicense.org)). Do whatever
you want with it.
The 13.3" panel's init sequence in `firmware/src/panel_t133a01.cpp` comes from Seeed
Studio's Seeed_GFX2 and stays under its MIT licence (notice in that file).
