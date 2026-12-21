<h1><img src="docs/logo/logo-readme.svg" width="40" height="45" align="absmiddle" alt=""> Plane Radar for ESP32 DevKit</h1>

*A fork of [MatixYo/ESP32-Plane-Radar](https://github.com/MatixYo/ESP32-Plane-Radar) for the ESP32 DevKit V1, with a larger 2.1″ screen option.*

A desk radar that shows the aircraft around you on a round screen, using live ADS-B data from [adsb.fi](https://adsb.fi/). Firmware for an **ESP32 DevKit V1** in two sizes. Flash it from your browser, join its setup WiFi, enter your location: no cloud account or app needed.

| Model | Screen | Build | Setup hotspot | Name on your network |
|---|---|---|---|---|
| **S** | 1.28″ GC9A01, 240×240 | `esp32dev_s` | `PlaneRadar-S-Setup` | `plane-radar-s.local` |
| **L** | 2.1″ GC9B72, 360×360, dimmable | `esp32dev_l` | `PlaneRadar-L-Setup` | `plane-radar-l.local` |

⚡ **[Flash it from your browser](https://grimmnorth.github.io/plane-radar/)** · 📖 **[Quick start guide](https://grimmnorth.github.io/plane-radar/start.html)**

## 🎬 Preview

<p align="center"><img src="docs/photos/plane-radar-timelapse.gif" width="440" alt="Plane Radar timelapse: aircraft moving across the radar"></p>

A timelapse of the radar running on a desk. Aircraft in range appear with heading lines, labels and altitude colours.

<table>
<tr>
<td align="center" width="50%"><img src="docs/photos/plane-info-tight.jpg" width="320" alt="Plane info card"></td>
<td align="center" width="50%"><img src="docs/photos/route-globe-tight.jpg" width="320" alt="Route globe"></td>
</tr>
<tr>
<td align="center" width="50%"><b>Tap</b> for plane info: airline, type, route, altitude and speed</td>
<td align="center" width="50%"><b>Hold</b> in plane info for the route globe and distance left; hold again for a QR code of the plane on <a href="https://adsb.lol/">adsb.lol</a></td>
</tr>
</table>

## 🔀 This fork compared with the original

| | Original | This fork |
|---|---|---|
| Board | ESP32-C3 Super Mini | ESP32 DevKit V1 |
| Screens | 1.28″, 240×240 | 1.28″ S and 2.1″ L (360×360) |
| Install | Build with PlatformIO | Flash from the browser |
| Updates | Reflash by hand | Signed updates from GitHub |
| Settings | A few options in the setup portal | Full settings page with a map picker |
| Plane details | Radar view | Info cards, airlines, flags, route globe |
| Alerts | None | Military, watchlist, emergency, overhead |
| Extras | Runway overlay | Turn prediction, idle clock, daily records, colour schemes |

The original column reflects the version this fork started from.

## ✈️ Features

- **Radar:** thin dim rings with a distance label, compass letters, and aircraft with optional heading lines, callsign and route labels that avoid each other, trails, altitude colours and type symbols
- **Routes:** origin › destination from [adsbdb](https://www.adsbdb.com/), with [hexdb.io](https://hexdb.io/) as a fallback
- **Alerts:** military <img src="docs/img/swatch-military.svg" width="12" height="12" alt="lime"> lime, watchlist <img src="docs/img/swatch-watchlist.svg" width="12" height="12" alt="pink"> pink and emergency squawk (7500/7600/7700) <img src="docs/img/swatch-emergency.svg" width="12" height="12" alt="red"> red highlights, with an arc on the screen edge pointing toward the plane (flashing, or a gentle fade in and out if you prefer), and an "overhead" pulse
- **Runways:** large airports, optionally medium ones, from [OurAirports](https://ourairports.com/)
- **Night mode:** between set hours or from sunset to sunrise; the S switches off, the L can dim
- **Colour schemes:** classic green, amber, ice blue, high contrast or night red, chosen on the settings page. They colour the rings, text, labels, runways and set-up screens; the alert colours stay the same
- **Plane info:** tap the button to step through the planes, nearest first: flag, airline, route, altitude, speed, heading, type, registration, squawk and distance. Hold the button for a globe of the route with airport flags and the distance left, and hold again on the globe for a QR code that opens the plane on [adsb.lol](https://adsb.lol/)
- **Cycle the label:** shows one plane's label at a time, moving from plane to plane, so a busy sky stays readable
- **Idle screen:** when no planes are in range, a clock and date (optionally the day's stats), with the rings faded behind it
- **Units:** km or miles, feet or metres, knots, mph or km/h
- **Settings page** in the browser, with a live view, a spotted log, daily stats, settings backup and restore, a map to pick your location, and a quick-pick list of busy airspaces around the world to try the radar anywhere
- **Looks after itself:** backup data feed ([adsb.lol](https://adsb.lol/)), a watchdog, a nightly restart (on by default), and signed updates from GitHub

## 🧰 What you need
- An **ESP32 DevKit V1** and a round screen: the 1.28″ GC9A01 (S) or the 2.1″ GC9B72 (L)
- Dupont jumper wires (no soldering needed), and a USB cable for the first flash
- A 2.4 GHz WiFi network
- Optional: a push button for an external control (see [Using the radar](#-using-the-radar))

## 🚀 Setup
1. **Wire the screen.** Connect it to the ESP32 as in [Wiring](#-wiring).
2. **Flash it from your browser.** Plug the ESP32 into a computer, open the [download page](https://grimmnorth.github.io/plane-radar/) in Chrome or Edge, and press **Connect** on your model's card (S or L). Pick the USB port in the list (like `ttyUSB0` or `COM3`). If it says "Failed to initialize", hold the **BOOT** button on the board while you press Install, and close any other tabs or programs using the board.
3. **Or flash it by hand.** Download the **full** image (`plane-radar-s-v…-full.bin` or `plane-radar-l-v…-full.bin`) and write it at offset **0x0** with [esptool-js](https://espressif.github.io/esptool-js/), or:
   ```bash
   esptool --port /dev/ttyUSB0 write-flash 0 plane-radar-s-v4.5.19-full.bin
   ```
4. **Connect it.** The screen shows the hotspot name and `192.168.4.1`. Join the radar's setup hotspot on your phone and choose your WiFi.
5. **Open the settings page.** Once connected, the screen shows a **QR code** for the settings page, with the radar's **IP address** under it as a backup. It stays up until you tap the button (or after 3 minutes). Open `http://<that IP>/radar` and set your location there: type it in, or press **Pick on a map**. To see the address again, hold the button for 3 to 10 seconds and let go. The `.local` names (`plane-radar-s.local`, `plane-radar-l.local`) only work on some networks, so use the IP address if they don't. It's also in your router's device list.

Later versions arrive over WiFi (see [Updates](#-updates)).

## 👆 Using the radar

| What the screen shows | BOOT button (GPIO 0) | What it does |
|---|---|---|
| <img src="docs/img/radar.png" width="260" alt="Radar"> | **Normal view** | The radar, with you in the centre and the range label on the outer ring |
| <img src="docs/img/plane-details.png" width="260" alt="Plane info"> | **Tap** | Plane info: highlights the nearest plane (the others dim) and shows its flag, airline, route and flight details. Tap again for the next plane out; past the furthest, or after 10 s, it goes back to the radar. The label at the right end of the divider shows which plane you are on (for example 2/5) |
| <img src="docs/img/route-globe.png" width="260" alt="Route globe"> | **Hold (in plane info)** | Shows a globe of the highlighted plane's route (airports, how far along it is, distance left). It stays up when you let go; tap to go back to the card, or it returns to the radar after 10 s. Needs the route's airport positions, so it does nothing for planes without a known route |
| <img src="docs/img/plane-qr.png" width="260" alt="Plane QR code"> | **Hold again (on the globe)** | Shows a QR code for the plane. Scan it with your phone to open the plane on [adsb.lol](https://adsb.lol/). Tap to go back to the card, or it returns to the radar after 10 s |
| <img src="docs/img/range.png" width="260" alt="Range"> | **Hold about 1 s, let go** (0.8 to 3 s) | Next range: 5 → 10 → 15 → 25 km, or 3 → 6 → 9 → 16 mi |
| <img src="docs/img/night.png" width="260" alt="Night"> | **Tap at night** | Wake a switched-off screen for a minute |
| <img src="docs/img/hold-5s.png" width="260" alt="5 seconds"> | **Hold 3 to 10 s, let go** | Shows the radar's IP address again (tap to go back). Only from the radar view. The hold hint on screen says "Let go: show IP" |
| <img src="docs/img/hold-20s.png" width="260" alt="20 seconds"> | **Hold 20 s** | Wipe WiFi and all settings, and restart into setup (a countdown shows for the last 10 s; let go to cancel). Only from the radar view: in plane info a long hold just keeps the globe up |

Don't hold BOOT while plugging in: that starts the ESP32's USB flashing mode.

**External button (optional):** wire any momentary push button between **D13** and the **GND** pin next to it, on the header that also carries EN and VIN (the left-hand header when the USB socket is at the bottom; these are the 2nd and 3rd pins up from the USB end). It does exactly what BOOT does, so the radar can be used without reaching BOOT. Dupont jumpers are enough: no resistor and no soldering. Unlike BOOT, holding it while the power goes on is harmless.

Stuck? The [quick start guide](https://grimmnorth.github.io/plane-radar/start.html) has a troubleshooting section.

Everything else is on the **settings page**. Changes apply when you save; the page is grouped as Location & time zone, Range & units, Look, On the map, When the sky is empty, Labels, Alerts, Screen & night mode, Night mode, and Updates & system. If the screen sits off-centre or slightly twisted in its case, use **Move right / Move down** and **Rotate** under **Adjust the screen position** (in Screen & night mode). **Backup → Download settings** saves everything to a file you can restore later, on either model.


## 🔄 Updates

Once a day, or when you press **Check for updates**, the radar checks the project's [GitHub Pages site](https://grimmnorth.github.io/plane-radar/) for a newer version. By default it installs the new version by itself; you can change **Updates from GitHub** (under Updates & system) to show an **Install** button with a short "What's new" list instead (the start-up screen then says "Update available"), or to not check at all. Settings and WiFi are kept.

Every update is signed (ECDSA P-256). The radar installs only firmware whose signature matches the public key built into it ([keys/](keys/README.md)), and checks the download's size and SHA-256. A new version has to fetch aircraft before it's kept; if it restarts before then, the radar goes back to the previous version.

<details>
<summary>For the maintainer: publishing a version</summary>

**Publishing a version** (repository owner): put the "What's new" lines in `release-notes.txt` first, under a `v4.5.5`-style line that matches the new version (it's skipped if it doesn't). Then either change `kFirmwareVersion` in `include/config.h` and push to `main` (publishing runs by itself), or use **Actions → Publish update → Run workflow** and enter the new version number. It builds both models, signs them with the `UPDATE_SIGNING_KEY` secret and publishes to Pages. **Actions → Release → Run workflow** then copies that version to the Releases page.
</details>

## 🔒 Privacy and security

The radar talks only to:

| Service | What it gets |
|---|---|
| adsb.fi (adsb.lol as backup) | Your location and range, every 5 seconds |
| adsbdb, hexdb.io | Callsigns of nearby aircraft (if routes are on), and of the plane you pick in plane info |
| GitHub Pages | A daily version check, and the download when updating (if updates are on) |
| pool.ntp.org, time.google.com | Time requests |
| cdnjs, OpenStreetMap | Only if you press **Pick on a map** (settings page): your browser loads the map, not the radar |

There are no accounts, analytics or cloud. The settings page has no password, so anyone on your WiFi can change settings and see your location. The page refuses requests from other websites and only answers to the radar's own IP and names. Browser firmware uploads are off by default.

## 🔌 Wiring

<img src="docs/img/wiring-s-3.png" width="520" alt="Model S wiring diagram">

<img src="docs/img/wiring-l-3.png" width="520" alt="Model L wiring diagram">

<details>
<summary>Pin list</summary>

| Screen pin | S (GC9A01) | L (GC9B72) |
|---|---|---|
| VCC / GND | 3V3 / GND | 3V3 / GND |
| SCL | GPIO 18 | GPIO 18 |
| SDA | GPIO 23 | GPIO 23 |
| CS | GPIO 5 | GPIO 16 |
| DC | GPIO 16 | GPIO 17 |
| RST | GPIO 17 | GPIO 5 |
| BL | 3V3 | GPIO 4 (dimmable) |
| Button (optional) | GPIO 13 and GND | GPIO 13 and GND |

The button is any momentary switch between GPIO 13 and GND, with no resistor needed. It works like the DevKit's BOOT button.

</details>

## 🛠️ Building from source

With [PlatformIO](https://platformio.org/):

```bash
pio run -e esp32dev_s -t upload   # S
pio run -e esp32dev_l -t upload   # L
pio run -t merge -e esp32dev_s    # single flashable image: .pio/build/esp32dev_s/firmware-merged.bin
```

Flashing the wrong model's build leaves the screen blank; flash the right one. The partition table has two app slots for updates; settings live in NVS and survive reflashing. Hardware settings are in `include/config.h`; the layout is drawn for 240×240 and scaled 1.5× for the L. Frames are drawn in strips (120 rows on the S, 90 on the L) to leave memory free for secure connections and the web server. `scripts/build_large_airports.py` regenerates the runway data. Every push to `main` is test-built on GitHub.


## 💬 Help and ideas
Questions about building, wiring, flashing or setting up, feature ideas, and photos of your build all go in [Discussions](https://github.com/GrimmNorth/plane-radar/discussions). If something is actually broken, open an [issue](https://github.com/GrimmNorth/plane-radar/issues/new/choose) and say which screen you have (S or L) and the firmware version shown on the settings page.

## 🙏 Thanks
- **[MatixYo/ESP32-Plane-Radar](https://github.com/MatixYo/ESP32-Plane-Radar)** (MIT), which this is forked from.
- **[oldjiberjaber/ESP32-Plane-Radar](https://github.com/oldjiberjaber/ESP32-Plane-Radar)**, whose 360×360 screen support the L follows.
- Live data from [adsb.fi](https://adsb.fi/) and [adsb.lol](https://adsb.lol/), routes from [adsbdb](https://www.adsbdb.com/) and [hexdb.io](https://hexdb.io/), airports from [OurAirports](https://ourairports.com/).

## 📝 Notes
- MIT licence. A hobby project, not affiliated with any of the data providers above.
- The additions in this fork were written with the help of an AI assistant (Claude), under my direction and testing on real hardware.
- Uses [LovyanGFX](https://github.com/lovyan03/LovyanGFX), [WiFiManager](https://github.com/tzapu/WiFiManager) and [ArduinoJson](https://github.com/bblanchon/ArduinoJson).
