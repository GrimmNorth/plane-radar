# Plane Radar

Firmware for an **ESP32 DevKit V1** (classic ESP32, 4 MB flash) with a round screen: **S** (small: 1.28″ GC9A01, 240×240) or **L** (large: 2.1″ GC9B72, 360×360). It shows a sonar-style **ADS-B radar** of the aircraft around your location, with a WiFi setup portal and a settings page in the browser.

This is a fork of [MatixYo/ESP32-Plane-Radar](https://github.com/MatixYo/ESP32-Plane-Radar) (MIT licence), reworked for the ESP32 DevKit. For the original ESP32-C3 Super Mini build and its 3D-printed case, see that project. The 360×360 screen support follows the approach of [oldjiberjaber/ESP32-Plane-Radar](https://github.com/oldjiberjaber/ESP32-Plane-Radar) (GC9B72 driver settings, drawing the frame in strips).

**Two builds, one codebase.** Each model gets its own firmware (PlatformIO env `esp32dev_s` or `esp32dev_l`), because the two screens use the same ESP32 pins for different signals. The L draws everything 1.5× larger and has a dimmable backlight. Each model has its own names so both can share a network: S is `PlaneRadar-S-Setup` / `plane-radar-s.local`, L is `PlaneRadar-L-Setup` / `plane-radar-l.local`. Below, names are for the S; use the L's for the L.

## What it does

1. **WiFi setup** (if needed): captive portal on the access point **`PlaneRadar-S-Setup`** (S) or **`PlaneRadar-L-Setup`** (L)
2. **Radar**: live aircraft from [adsb.fi](https://opendata.adsb.fi/) (backup: [adsb.lol](https://adsb.lol/)), with routes, alerts, runways, night mode and daily stats

After WiFi is saved the radar reconnects by itself. Aircraft data is fetched every 5 s on a background task, and the screen redraws 4 times a second with positions dead-reckoned in between.

## Controls (BOOT button, GPIO 0)

| Action | Effect |
|--------|--------|
| **Short tap** | Cycle range preset (5 → 10 → 15 → 25 km); saved to flash |
| **Tap at night** | Wake the screen for a minute while night mode has it off |
| **Hold 3 s** | Clear Wi‑Fi, location, and all settings; reboot into setup portal |

Don't hold BOOT while plugging the radar in: on the ESP32 that starts the chip's USB flashing mode instead of the firmware. Hold it once the radar is running.

## Wi‑Fi setup portal

**First-time setup** (no saved Wi‑Fi):

1. Connect to **`PlaneRadar-S-Setup`** (or **`PlaneRadar-L-Setup`**)
2. Open **`http://plane-radar-s.local`** (or `plane-radar-l.local`) or **`http://192.168.4.1`** — both are shown on the yellow setup screen; captive portal may open automatically
3. Set home Wi‑Fi, then save

**Reconfigure anytime** (after the device is on your network):

1. Open **`http://plane-radar-s.local`** or **`http://<device-ip>`** (e.g. from your router or serial log at boot)
2. Change WiFi or location; everything else is on the radar settings page

The same portal runs on the setup AP and on the device’s LAN IP while connected to Wi‑Fi. mDNS hostname is `plane-radar-s` → **plane-radar-s.local** (L: `plane-radar-l.local`) (`kPortalHostname` in `config.h`). Some clients resolve `.local` slowly; use the IP if needed.

The Wi‑Fi page only asks for **latitude / longitude** besides the network. Everything else is on the radar settings page.

## Radar settings page

Open **`http://plane-radar-s.local/radar`** (or **`http://<device-ip>/radar`**, or the **Radar settings** button on the portal home page). Changes apply straight away — no restart. Settings are stored in NVS.

The page shows the basics first; the extras sit under **More settings**. Out of the box the screen is kept simple: only the nearest 4 aircraft are labelled, labels show the callsign and route (the highlighted plane also gets type and altitude), and altitude colours, trails, climb arrows and the sweep are off. Military and watchlist aircraft share one pink highlight with `MIL` or `WATCH` under the callsign; emergencies are red. Labels shift above, below or to the other side of a plane to avoid covering each other, nearest planes first. **No labels** shows symbols only (an emergency still gets its label). The firmware version is shown in the status panel, the portal title and the boot log.

| Section | Options |
|---------|---------|
| **Location & range** | Latitude / longitude (typed, or picked on an OpenStreetMap map), range preset, km or miles, runway overlay (optionally including medium airports) |
| **Display** | Which direction is at the top of the screen, altitude ceiling, how many aircraft to label, text size (80–130%), short labels, colour by altitude, trails, aircraft-type symbols (helicopter / light / heavy), nearest-aircraft highlight with speed, climb/descend arrows, radar sweep, clock when no aircraft are inside the rings (with a “planes today” count) |
| **Alerts** | Military highlight and new-military flash, emergency squawks (7500/7600/7700: flashing symbol, code in the tag, red screen-edge flash), “overhead” pulse within 1–5 km, watchlist (types, callsign prefixes, registrations or hex codes) |
| **Routes** | Origin › destination for airline flights ([adsbdb](https://www.adsbdb.com/), with [hexdb.io](https://hexdb.io/) as a fallback) |
| **Night mode** | Screen off between two hours, or from sunset to sunrise at the radar's location (worked out on the radar), using NTP time and a selectable time zone. On the L: a brightness setting, and night mode can dim the screen instead of switching it off |
| **System** | Backup data feed ([adsb.lol](https://adsb.lol/)) when adsb.fi fails; firmware updates from the browser (off by default); optional nightly restart (default 4am). A watchdog also restarts the radar if no aircraft data arrives for 3 minutes or memory stays very low; after 3 no-data restarts in a row it waits 30 minutes between tries, so a feed outage doesn't cause a restart loop. The status panel shows why it last restarted and turns the memory line amber when it's tight. On-screen messages (see below) |

Restarts the radar does itself (nightly or watchdog) keep today's stats and the spotted log; cutting the power clears them. With night mode on, those restarts also keep the screen dark until the clock is set and night mode has checked the time (pressing the button shows the radar straight away).

The settings page and the WiFi portal's save/restart/erase pages refuse requests sent from other websites (a request carrying another site's `Origin`/`Referer` header). Requests with neither header, like `curl` or Home Assistant, still work. The radar also only answers to its own names and addresses — its IP, `plane-radar-s` / `plane-radar-l`, with `.local` (or `.lan`, `.home`, `.home.arpa`, `.localdomain`) — which blocks DNS rebinding tricks. There's still no password, so anyone on your WiFi can change settings.

Below the form: status (aircraft, network, time, data feed, uptime, last restart, memory), today's stats (planes seen, highest, lowest, fastest, closest) and links to:

- **Live view** (`/radar/live`) — a north-up mirror of the radar in the browser, refreshed every 2 s (JSON at `/radar/data.json`)
- **Spotted log** (`/radar/log`) — the last 50 aircraft with time, type, route and closest approach

**Backup and restore:** **Download settings** saves every setting (including your location) to `plane-radar-settings.json`; **Restore from file** loads one back, for example after a reset. A restore never switches on browser updates. Settings a backup doesn't mention (from an older version) keep their current values.

**Messages** (off by default — turn on under System): `http://plane-radar-s.local/radar/message?text=Hello&seconds=20` shows a banner on the screen (GET or POST).

**Updates from GitHub:** once a day (and when you press **Check for updates** in the status panel) the radar looks for a newer version on this project's GitHub Pages site (`https://grimmnorth.github.io/plane-radar/`). By default it tells you in the status panel and installs when you click **Install**; it can also install by itself, or be turned off (**Updates from GitHub** under System). It shows its progress on the screen and restarts when done; settings and WiFi are kept.

The site carries `manifest.json` (version, file, size, SHA-256) and `manifest.sig`, an ECDSA P-256 signature made with the project's private key. The radar ignores anything that doesn't verify against the public key built into it (`keys/update_public_key.pem`, see [keys/README.md](keys/README.md)), and throws away a download that doesn't match the manifest. A new version has to fetch aircraft successfully before it's kept: if it restarts before then, the bootloader goes back to the previous version and the status panel says so.

**Browser updates:** the firmware uses a two-slot partition table (`partitions/plane_radar_ota.csv`). After one USB flash, tick **Allow firmware updates from the browser** in Radar settings, upload `.pio/build/esp32dev_s/firmware.bin` (or `esp32dev_l`) on the portal's **Update** page, then untick it again — while it's on, anyone on your WiFi can install firmware.

After connecting at start-up, the screen shows the radar's IP address and name for 5 seconds, the easiest way to find the settings page when `.local` names don't work on your computer.

After a reset, the device reboots and shows the setup screen immediately (no “Connecting” loop on stale credentials).

## Radar display

### Grid

- Dark blue background, subdued green rings and crosshairs
- White **N / S / E / W** at the bezel; range label on the **east** spoke (ring 3 = ¾ of outer radius)
- White center dot

Layout and colors: `include/ui/radar_theme.h`.

### Range presets

| Ring 3 label | Outer radius (aircraft scale) |
|------------|-------------------------------|
| 5 km / 3 mi | ~6.7 km |
| 10 km / 6 mi | ~13.3 km (default) |
| 15 km / 9 mi | ~20 km |
| 25 km / 16 mi | ~33.3 km |

Preset and miles/km choice persist across reboot (`planeradar` NVS namespace).

### Runways

- Airports from OurAirports (`large_airport`, plus `medium_airport` when **Include medium airports** is on); all open runway strips in range (helipads excluded)
- Teal runway lines with one ICAO label per airport (e.g. `EHAM`); toggle on the radar settings page
- Update the embedded list: `python3 scripts/build_large_airports.py` (or pass local `airports.csv runways.csv`)

### Aircraft

- **Inside the outer ring** — red heading triangle, magenta speed vector (clipped at the ring), callsign / type / altitude tags
- **Outside the ring** (still within ADS-B fetch) — small **red dot on the screen rim** at the correct bearing (direction cue; not distance-accurate past the ring)
- **Tags** — placed toward the **center**: west (left) → tag on the **right** of the symbol; east (right) → tag on the **left**

As range decreases (or aircraft approach), targets move inward; beyond-ring dots become full symbols when they cross the outer ring.

### ADS-B

- Source: `https://opendata.adsb.fi/api/v3/`
- Fetch radius: `ui::radar::fetchRadiusKm()` — scales with the active preset to roughly the screen edge (so rim dots have data)
- Poll interval: `kAdsbFetchIntervalMs` (5 s) in `config.h`
- Ground aircraft hidden by default (`kAdsbShowGroundAircraft`)

## Privacy

The radar only talks to these services, and sends:

| Service | What it sends |
| --- | --- |
| [adsb.fi](https://adsb.fi/) (and [adsb.lol](https://adsb.lol/) as backup) | Your radar's location and range, every few seconds |
| [adsbdb](https://www.adsbdb.com/) and [hexdb.io](https://hexdb.io/) | Callsigns of nearby aircraft, to look up routes (only if routes are on) |
| [GitHub](https://github.com/) | A daily request to this project's GitHub Pages site for the latest version, and the download when updating (only if updates are on) |
| `pool.ntp.org` / `time.google.com` | Time requests |
| [cdnjs](https://cdnjs.com/) and [OpenStreetMap](https://www.openstreetmap.org/) tiles | Only if you press **Pick on a map**: your browser (not the radar) loads the map library and map tiles for the area shown |

Nothing else leaves the radar: no accounts, analytics or cloud. Anyone on your WiFi can open the settings page, which shows the location you set.

## Configuration

Edit **`include/config.h`** for hardware and behavior:

| Area | Keys / notes |
|------|----------------|
| Portal | `kPortalApName`, `kPortalIp`, `kPortalHostname` / `kPortalHostUrl` (mDNS; needs `-DWM_MDNS` in `platformio.ini`) |
| Wi‑Fi timing | connect attempts, reconnect grace, portal timeout (`0` = no timeout) |
| BOOT | `kBootPin`, `kBootResetHoldMs`, `kBootTapMinMs` |
| Display SPI | pins, `kDisplayInvert`, `kDisplayRgbOrder`, `kDisplaySpiWriteHz` |
| Default location | `kDefaultRadarLat`, `kDefaultRadarLon` (until portal overrides) |
| ADS-B | `kAdsbFetchIntervalMs`, `kAdsbShowGroundAircraft` |

Range presets: `include/ui/radar_range.h` (`kRangePresets`).

## Project layout

```
include/
  config.h
  hardware/
    lgfx_config.hpp
    display.h
    display_font.h
  data/
    large_airports.h
  ui/
    radar_theme.h
    radar_range.h
    radar_display.h
    runway_overlay.h
    status_screens.h
  services/
    wifi_setup.h
    radar_location.h
    adsb_client.h
data/
  ui_font.vlw              — embedded smooth UI font (Noto Sans Bold)
scripts/
  build_large_airports.py  — regenerates the airport/runway data
  merge_firmware.py        — PlatformIO "merge" target (single flashable image)
  merge-firmware.sh
src/
  main.cpp
  data/
    large_airports_data.cpp
  hardware/
  ui/
  services/
```

## Wiring (ESP32 DevKit V1)

| Screen pin | S: 1.28″ GC9A01 | L: 2.1″ GC9B72 |
|------------|--------------|------------------|
| VCC | 3V3 | 3V3 |
| GND | GND | GND |
| SCL (SCLK) | GPIO **18** | GPIO **18** |
| SDA (MOSI) | GPIO **23** | GPIO **23** |
| CS | GPIO **5** | GPIO **16** |
| DC | GPIO **16** | GPIO **17** |
| RST | GPIO **17** | GPIO **5** |
| BL (backlight) | 3V3 (if present) | GPIO **4** (PWM, dimmable) |
| SDO, TE | not used | not used |

The on-board **BOOT** button (GPIO 0) is the only control.

## Build and flash

With [PlatformIO](https://platformio.org/) and the board on USB:

```bash
pio run -e esp32dev_s -t upload   # S: 1.28" radar
pio run -e esp32dev_l -t upload   # L: 2.1" radar
pio device monitor
```

- PlatformIO envs: **`esp32dev_s`** (S, 240×240) and **`esp32dev_l`** (L, 360×360). Flashing the wrong one leaves the screen blank; reflash the right one.
- The L can't hold a whole 360×360 frame in memory, so it draws each frame as three 360×120 strips (43 KB, less than the S's 58 KB frame).
- Serial: **115200** baud
- The first USB flash also writes the two-slot partition table; settings and WiFi live in NVS and survive later flashes

### Web-flashable image

A single `.bin` for [esptool-js](https://espressif.github.io/esptool-js/) and similar browser flashers (ESP32, 4 MB, flash at **0x0**):

```bash
./scripts/merge-firmware.sh            # writes release/plane-radar-merged.bin
./scripts/merge-firmware.sh --no-build # merge only
```

Or with PlatformIO alone (output: `.pio/build/esp32dev_s/firmware-merged.bin`):

```bash
pio run -e esp32dev_s
pio run -t merge -e esp32dev_s
```

### CI and publishing (GitHub Actions)

| Workflow | When | Output |
|----------|------|--------|
| [Build](.github/workflows/build.yml) | Push / PR to `main` | Artifact `plane-radar-firmware` with both builds (~90 days) |
| [Publish update](.github/workflows/publish.yml) | `kFirmwareVersion` changes on `main` | Signed updates for both radars on the GitHub Pages site: `manifest.json` / `manifest.sig` with `plane-radar-s-vX-*.bin` (S), `manifest-l.json` / `manifest-l.sig` with `plane-radar-l-vX-*.bin` (L), `SHA256SUMS` and a small download page |

To publish a version, go to **Actions → Publish update → Run workflow**, type the new version (e.g. `4.0.4`) and run it: it sets `kFirmwareVersion` in `include/config.h`, saves that to `main` and publishes. It refuses a version that isn't newer or isn't in the form `4.0.4`. (Changing `kFirmwareVersion` and pushing to `main` does the same.) The workflow builds the firmware, signs the manifest with the `UPDATE_SIGNING_KEY` secret and puts everything on the Pages site, which radars on v4.0 or later check daily. It refuses to publish if the secret doesn't match `keys/update_public_key.pem`. Pushes that don't change the version publish nothing.

To also list a version on the **Releases** page, run **Actions → Release → Run workflow** ([release.yml](.github/workflows/release.yml)). It copies the files that are live on Pages into a GitHub Release, tagged at the commit they were built from. Radars don't use the Releases page.

One-time setup: **Settings → Pages → Source: GitHub Actions**, and the `UPDATE_SIGNING_KEY` secret (see [keys/README.md](keys/README.md)).

Downloads (latest version) are on the [Pages site](https://grimmnorth.github.io/plane-radar/):

- **`-full.bin`**: first install, flashed over USB at **0x0** (`plane-radar-s-…` or `plane-radar-l-…`)
- **`-ota.bin`**: installed by the radar itself; or upload it on the portal's **Update** page (turn on browser updates first, off again after)

## Dependencies

- [LovyanGFX](https://github.com/lovyan03/LovyanGFX)
- [WiFiManager](https://github.com/tzapu/WiFiManager)
- [ArduinoJson](https://github.com/bblanchon/ArduinoJson)
