# scheff-m17

An [M17](https://m17project.org) digital-voice client for ESP32 boards. It
talks to M17 reflectors (mrefd, URF and VEX) over the Internet, with no radio
involved, using Codec 2 at 3200 bit/s. It belongs to the same family as
scheff-zello and scheff-echolink, and looks and works much like them.

**Install from the browser:** [oumike.github.io/scheff-m17](https://oumike.github.io/scheff-m17/)

It runs on the same boards as scheff-zello and scheff-echolink:

| Board | Env (`--<env>`) | Chip |
| --- | --- | --- |
| M5Stack Tab5 | `tab5` (default) | ESP32-P4 + C6 |
| LilyGO T-Display-P4 | `tdisplay-p4` | ESP32-P4 + C6 |
| Nicolai Electronics Tanmatsu | `tanmatsu` | ESP32-P4 + C6 |
| LilyGO T-Deck / T-Deck Plus | `tdeck` | ESP32-S3 |
| Seeed Wio Tracker L2 | `wio-tracker-l2` | ESP32-S3 |
| M5Stack Cardputer-Adv | `cardputer-adv` | ESP32-S3, no PSRAM |
| Waveshare ESP32-S3-LR1121-OLED-1.54 | `waveshare-lr1121` | ESP32-S3 |
| M5Stack CardputerZero | Linux `.deb` (see below) | aarch64 |

## What works (in code)

- Wi-Fi onboarding on the touch screen, or from a phone through a setup
  hotspot and web page.
- The reflector list is downloaded from the public M17 hostfile after Wi-Fi
  connects, about 200 reflectors. You can add your own and keep favorites.
- Linking to a reflector module (`CONN`/`ACKN`/`NACK`, `PING`/`PONG`,
  `DISC`).
- Receiving voice streams: Codec 2 3200, and the voice half of 1600.
- Transmitting while the talk button is held: Codec 2 3200, 40 ms frames,
  with a random stream ID and the last frame flagged.
- **Chat** screen:
  - the current talker in large text
  - a heard list
  - a half-duplex talk button that won't key over another station
- Schefflera screensaver, as in scheff-zello.
- USB headset on the Tab5's and Tanmatsu's USB-A port.
- QRZ.com: name and location of the stations you hear, and logging QSOs to
  your QRZ Logbook.
- Backup and restore to the microSD card from the device or the web page.
- Signed over-the-air updates from GitHub releases.
- Serial console.

It hasn't been tested on a device yet, on any board.

## Hardware

### M5Stack Tab5

| Function | Details |
| --- | --- |
| Display | 5" 720x1280 MIPI-DSI LCD, 2 lanes: ST7123, ST7121 or ILI9881C, identified at boot by the touch controller beside it (ST7123/ST7121 touch at 0x55, or GT911). Backlight PWM on GPIO22 |
| I/O expanders | PI4IOE5V6408 at 0x43 and 0x44 on I2C SDA 31 / SCL 32. They switch the speaker amp, LCD/touch reset, the C6's power and the USB-A port's 5 V |
| Audio | ES8388 DAC at 0x10 and ES7210 microphone ADC at 0x40 on one I2S port: MCLK 30, BCLK 27, WS 29, DOUT 26, DIN 28 |
| Wi-Fi | ESP32-C6 over ESP-Hosted SDIO (CLK 12, CMD 13, D0–D3 11/10/9/8, reset 15) |
| PTT | No button: hold the on-screen talk button in Chat, or use `ptt` |
| Storage | microSD on SDMMC slot 0, 4-bit |
| USB headset | USB-A host port (see below) |

#### USB headset

Plug a USB headset or USB sound card (UAC 1.0, e.g. a C-Media adapter) into
the USB-A port.

- While a headset is plugged in, its microphone feeds transmit and its
  earphones get receive audio.
- When it's unplugged, the built-in mic and speaker take over again.
  Hot-plugging works.
- The device needs a 16-bit PCM format at 8, 16, 24, 32 or 48 kHz. It is
  converted to Codec 2's 8 kHz mono.
- `mic_gain` only affects the built-in microphones.
- To turn the feature off, disable `CONFIG_M17_USB_AUDIO` (menuconfig: M17
  Client).

The same applies to the Tanmatsu.

### LilyGO T-Display-P4

- ESP32-P4 (pre-rev-3.0 ECO2 silicon) with 16 MB flash; Wi-Fi is the ESP32-C6
  over the ESP-Hosted fork in `third_party/esp_hosted`, which must match the
  C6's slave firmware (the LilyGO factory image does).
- Hold the **BOOT button** (GPIO35) to talk, or the on-screen Talk button.

### Nicolai Electronics Tanmatsu

- ESP32-P4 with 16 MB flash and 32 MB PSRAM, Wi-Fi on its ESP32-C6 over
  ESP-Hosted, power-cycled through the coprocessor at boot. Board support is
  [badge-bsp](https://github.com/badgeteam/esp32-component-badge-bsp).
- The 800x480 LCD in landscape and the full keyboard: arrows and Tab move
  between controls, Enter presses, Esc (or Backspace outside a text field)
  goes back, and the volume keys or F5/F6 set the volume. **Hold Space** to
  talk when no text field has focus, or **F1** from anywhere. The **Power**
  button is the screen button, and any key wakes the screensaver.
- The Tanmatsu has **no microphone**: plug a USB audio adapter or headset into
  the USB-A port to talk. Without one, playback is the ES8156 DAC into the
  speaker and headphone jack.
- Flashing this firmware replaces the badge.team launcher;
  [recovery.tanmatsu.cloud](https://recovery.tanmatsu.cloud) puts it back.

### LilyGO T-Deck / T-Deck Plus

- ESP32-S3 with 16 MB flash and 8 MB PSRAM, using the S3's own Wi-Fi.
- The 320x240 touch LCD with the compact layout. The keyboard types into text
  fields; **hold Space** to talk when no text field has focus, or use the Talk
  button on screen. Any key wakes the screensaver.
- Audio is the ES7210 microphone ADC and the MAX98357A speaker amplifier. The
  LoRa radio and GPS are left off.

### Seeed Wio Tracker L2

- ESP32-S3 with 16 MB flash and 8 MB PSRAM, using the S3's own Wi-Fi.
- 320x240 NV3031B LCD with GT911 touch and the on-screen keyboard. Hold the
  **user button** (GPIO0) to talk, or the Talk button on screen.
- Audio is the ES8311 DAC and the ES7243E microphone ADC; the battery is read
  through the ADS1115. The LoRa radio and GNSS stay off.

### M5Stack Cardputer-Adv

- ESP32-S3 with **8 MB flash and no PSRAM** (`partitions_8mb.csv`: two 3 MB
  app slots). Everything shares internal RAM, so the build is trimmed
  (`CONFIG_M17_LOW_MEMORY`): at most 600 reflectors from the hostfile, a
  leaner Wi-Fi driver, dynamic TLS and FAT buffers, and smaller fonts.
- The 240x135 LCD above the keyboard. **Hold Space** to talk (unless typing),
  or hold **G0**. The arrows are fn+; . , / (plain ; . , / when no text field
  has focus), **`** or Backspace goes back, and - / = set the volume. Any key
  wakes the screensaver.
- Audio is the ES8311 codec: the MEMS microphone and the speaker.

### Waveshare ESP32-S3-LR1121-OLED-1.54

- ESP32-S3 with 16 MB flash and 8 MB PSRAM, using the S3's own Wi-Fi. The
  LR1121 LoRa radio is unused (held deselected).
- A 1.54" 128x64 SSD1309 OLED and four buttons, with its own small UI
  (`ui_oled.c`) instead of the touch screens: the reflector and module, link
  state, who is talking (or TX), Wi-Fi and battery. A reflector line or
  talker name too long for the screen scrolls by. Setup that needs typing
  (Wi-Fi, callsign, reflectors) is done on the web config page.

  | Button | Home | Menus |
  | --- | --- | --- |
  | **PTT** | hold to talk; wakes the screen and leaves any menu | |
  | **BOOT** (left) | volume down / hold: screen off | up / hold: 10 up |
  | **MENU** (middle) | the menu (link a reflector from favourites, recent or the full list, then a module; unlink; volume) / hold: Info (IP, config URL, access code) | select / hold: back |
  | **PWR** (right) | volume up (held 3 s it switches the board off) | down / hold: 10 down |

- The screen goes dark after 60 s without a button press; someone talking
  lights it. If Wi-Fi has had no address for 60 s, the setup hotspot comes up
  alongside the retries; **holding MENU and BOOT for 3 s** starts it at any
  time, for 10 minutes.
- The motor buzzes when someone starts talking.
- There is no microSD slot: backups are downloaded and imported on the web
  config page (its SD card buttons are hidden), and the reflector list lives
  in flash.
- Audio is the ES8311 DAC into the speaker amplifier and the ES7210 microphone
  ADC (two microphones, averaged); the battery is read through the BQ27220
  fuel gauge.

## Build

PlatformIO downloads and manages ESP-IDF itself:

```bash
git clone --recursive https://github.com/oumike/scheff-m17.git
scripts/build-upload-monitor.sh --just-build    # compile only (Tab5)
scripts/build-upload-monitor.sh --tdeck --just-build   # another board, by env
scripts/build-upload-monitor.sh                 # build + flash + monitor
scripts/build-upload-monitor.sh --port /dev/cu.usbmodem1101
scripts/build-upload-monitor.sh --fullclean     # fullclean first
scripts/build-upload-monitor.sh --erase         # erase flash first (wipes settings)
```

If the clone wasn't recursive, run
`git submodule update --init --recursive`. ESP-Hosted carries a nested
protobuf-c submodule.

- The script uses its own PlatformIO core (`~/.platformio-p4`), so other
  projects' `espressif32` versions don't replace the pioarduino platform.
- ESP-IDF needs build paths without spaces. The script builds in
  `~/.platformio-p4/build/scheff-m17`; `M17_BUILD_DIR` overrides that.
- Each env writes its own `sdkconfig.<env>`. The defaults are layered:
  `sdkconfig.defaults`, then ESP-IDF's per-chip `sdkconfig.defaults.esp32p4`
  or `.esp32s3`, then the env's `sdkconfig.pio.*.defaults` (see
  `platformio.ini`). Two envs can't build at once in the same checkout: they
  share `managed_components/`.
- With plain ESP-IDF (v5.5.4+), add the board's defaults, e.g. for the Tab5:
  `idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.pio.defaults;sdkconfig.pio.p4.defaults;sdkconfig.pio.tab5.defaults" set-target esp32p4 build`.
- If boot fails with a chip-revision error, enable
  `ESP32P4_SELECTS_REV_LESS_V3` in menuconfig.

### M5Stack CardputerZero (Linux)

The CardputerZero runs Scheff M17 as a Linux app (aarch64, Debian trixie)
from `linux/`: the shared `main/` sources plus Codec 2 build against ESP-IDF
shims in `linux/compat/`. Builds run in an arm64 Debian trixie container
(Docker; native on Apple Silicon and arm64 Linux):

```bash
scripts/build-cardputer-zero.sh          # build + ctest (keyboard tests)
scripts/build-cardputer-zero.sh --deb    # also dist/scheff-m17-cardputer-zero-vX.Y.Z_arm64.deb
scripts/build-cardputer-zero.sh --clean  # from scratch
```

Hold Space to talk. Wi-Fi is left to the OS (NetworkManager), the web
config listens on port 8573, settings live in `~/.config/scheff-m17` and data
in `~/.local/share/scheff-m17`. Updates come as a new `.deb` instead of
over-the-air, and the screensaver blanks the screen without switching off the
backlight.

### Releases

Actions → **Release** (or `gh workflow run release.yml -f version=X.Y.Z`)
builds every board, signs the over-the-air images, tags `vX.Y.Z`, and
publishes `RELEASE_NOTES.md` as the notes with, for each `<env>` in the table
at the top:

| Asset | Use |
| --- | --- |
| `scheff-m17-<env>-vX.Y.Z.bin` | Full image for `esptool.py write_flash 0x0`, and the one to install with [bmorcelli's Launcher](https://github.com/bmorcelli/Launcher) |
| `scheff-m17-<env>-vX.Y.Z-app.bin` | App only (`ota_0`, `0x20000`) |
| `scheff-m17-<env>-vX.Y.Z-ota.bin` (+ `.sig`) | The same app image and its signature, fetched by [over-the-air updates](#over-the-air-updates) |

The release then builds `scheff-m17-cardputer-zero-vX.Y.Z_arm64.deb` from the
tag and attaches it, and redeploys the [browser flasher](https://oumike.github.io/scheff-m17/)
(`pages.yml`, from `site/` and `scripts/build-site.py`) with the new images.
It also submits the `.deb` to the CardputerZero App Store (`app-store.yml`,
which can be run by hand to retry; it needs the `store` environment's
`CZDEV_CREDENTIALS` secret, the maintainer's `~/.czdev/credentials`).

Launcher lists the full images per board from LauncherHub:

| Board | Launcher category |
| --- | --- |
| `tdeck` | `t-deck` |
| `tab5` | `tab5` |
| `tdisplay-p4` | `t-display-p4` |
| `wio-tracker-l2` | `seeedstudio_wio_tracker_l2` |
| `cardputer-adv` | `cardputer-adv` |

The Tanmatsu and the Waveshare LR1121 board have no Launcher port. Under
Launcher the device runs Launcher's partition table. Installed from the full
image (from LauncherHub or the SD card), Launcher reads our partition table
and adds a 448 KB `storage` FAT partition for the reflector lists. Installed
from the `-app.bin` there is none, and the lists live on the microSD card in
`/sdcard/m17/`. Over-the-air updates are off under Launcher (it keeps itself
in one of the app slots); update from Launcher instead.

`scripts/package-firmware.py` copies a build's images to `dist/` under these
names after checking the bootloader and partition table offsets (and that the
bootloader ends before the table), that the factory image leaves `otadata`
blank and holds `firmware.bin` at `ota_0`, and that the app fits both slots.

### Flash layout

```
nvs       0x9000    24K  settings
otadata   0xF000     8K  which app slot boots
ota_0     0x20000  5.9M  application
storage   0x610000   4M  FAT, mounted at /data: reflector lists
ota_1     0xA10000 5.9M  the other app slot, for over-the-air updates
```

NVS and storage sit where the older single-app layout had them, so moving to
this layout keeps the settings and the reflector list. App rollback is on;
on the P4 that only fits the 24 KB before the partition table with the
bootloader logging at WARN level (`sdkconfig.defaults`).

### Over-the-air updates

Account → **Firmware update** and the web config's **Firmware update**
section show the installed version and check this repository's GitHub
releases (20 s after Wi-Fi comes up, then daily, or on demand). Installing
is always a tap or a click: the device downloads
`scheff-m17-<board>-v<ver>-ota.bin` from the latest release straight from
GitHub over HTTPS into the spare app slot, checks its ECDSA P-256 signature
(`.sig`) against the public key built in (`main/ota_signing_pubkey.h`) and
only then boots it. An image that doesn't stay up for 30 s is rolled back by
the bootloader. Settings and reflectors are kept.

A device still on the old single-app layout (or running from any table
without this project's two app slots, such as under Launcher) says so and
offers no update; one USB flash of a full release image moves it over.

The signing key is `ota_signing_key.pem` at the repository root (git-ignored;
back it up). The **Release** workflow reads it from the `OTA_SIGNING_KEY`
secret of the `release` environment, signs each `-ota.bin`, checks the
signature against the committed public key, and refuses to release without
it. Changing keys means regenerating `main/ota_signing_pubkey.h`
(`openssl ec -in ota_signing_key.pem -pubout`), and devices on the old key
need one USB flash.

## Touch UI

- **Wi-Fi Setup** appears on first boot:
  - Scan for networks and pick one, or type the network name.
  - Enter the password and tap **Join**.
- **M17 Callsign** comes next. Enter your amateur radio callsign, up to 9
  characters such as `N0CALL` or `EA/G4KLX-7`. It goes out with every
  transmission. Reflectors reject callsigns that don't look like one.
  - If the microSD card holds a `scheff-m17-backup*.xml`, the device offers
    to restore the newest one before onboarding.
- **Home**:
  - Your callsign is at the top, with these buttons:
    - **Account** opens your callsign, QRZ login, backups and firmware
      updates (below).
    - **Wi-Fi** reopens network setup.
    - **List** downloads the reflector list again.
  - The status line shows whether the list is loading and how many
    reflectors there are.
  - **Search** by designator, name or host, or pick a group: **Favorites**,
    **M17** (mrefd), **URF**, **VEX** or **Other**.
  - **Tap** a reflector to pick a module from the ones it lists, then link.
    Reflectors with a single module link straight away.
  - Each reflector's **gear** lets you **Edit** it or make it a
    **Favorite**. Favorites show in gold.
  - **Create Manual** adds a reflector by hand: designator, name,
    host/IP, port and modules.
  - Edited and manual reflectors are never changed by hostfile updates.
- **Account**:
  - **Callsign**.
  - **QRZ username** and **password** turn on lookups through the QRZ XML
    Data API. Without an XML subscription QRZ returns only the name.
  - **QRZ Logbook API key** (from *My Logbook > Settings* on qrz.com) turns
    on logging. QRZ may require a subscription for API inserts; its reason
    is shown if an upload is refused.
  - A status line shows whether QRZ is logged in.
  - **Backup** writes `scheff-m17-backup.xml` to the microSD card;
    **Restore** loads the newest backup from it and restarts.
  - **Firmware update** shows the installed version and checks for, or
    installs, a newer release (see
    [Over-the-air updates](#over-the-air-updates)).
- **Chat** opens once linked:
  - The title shows the reflector and module (e.g. `M17-M17 C`).
  - Below it is the current talker, then the stations heard recently, with
    how long ago and for how long.
  - With a QRZ login, the talker and heard stations also show their name
    and location.
  - With a Logbook API key, **Log QSO to QRZ** picks a heard station and
    logs it: mode DIGITALVOICE, submode M17, band from
    `CONFIG_M17_QRZ_LOG_BAND` (default 70cm), with the reflector and module
    in the comment.
  - The large button is **green** when you can talk; hold it to transmit.
  - It turns **red** while someone else is talking, and won't key up over
    them.
  - **Leave** unlinks. If the reflector drops the link, an *Unlinked* notice
    explains why.
- **Screensaver** after two idle minutes:
  - A schefflera bounces round a black screen, carrying the link status or
    the current talker.
  - The backlight goes off after another ten minutes.
  - A tap on the dark screen lights it again.
  - **Hold for two seconds** to return to the UI.

## Web config

- **Unlock the page** with the four-character access code shown on the
  Account screen (**Web access**) and printed on the console. It changes on
  every start. Five wrong tries block login for 30 seconds.
- **Until Wi-Fi connects**, the device runs an open hotspot named
  `Scheff-M17-Tab5-XXXX`.
  - Join it, then browse to `http://192.168.4.1`. There is no captive
    portal, so phones don't open the page on their own.
  - Afterwards the page is at `http://<device IP>`.
- **The page sets** Wi-Fi, your callsign and QRZ login and API key. A
  blank password or key keeps the saved one.
- **Audio:** *Speaker boost* (off, or +1 to +24 dB) makes received audio louder
  than the volume control alone, for boards whose speaker is quiet at 100%.
  Peaks that would clip are rounded off rather than cut flat, so high
  settings mostly just sound compressed.
- **Reflectors:** search or pick a group; ☆/★ toggles a favorite; you can
  add, edit, delete, or refresh the list.
- **Firmware update:** check for and install a newer release (see
  [Over-the-air updates](#over-the-air-updates)).
- **Backup:** download or upload `scheff-m17-backup.xml` (settings and the
  reflector list), or export/import it at the root of the microSD card.
  - It contains the Wi-Fi password and QRZ password and API key in readable
    form.
  - Imports are validated before anything changes.

HTTP isn't encrypted. Use a trusted network, and don't forward the port to
the Internet.

## Serial console

```
m17> wifi MySSID MyPassword
m17> set callsign N0CALL
m17> list M17-M17             # search the reflector list
m17> connect M17-M17 C        # or: c ref.example.org:17000 A
m17> ptt on                   # or hold the on-screen button
m17> ptt off
m17> heard
m17> dc
m17> refresh                  # download the reflector list again
m17> set volume 60
m17> set mic_gain 30
m17> loopback on              # mic -> speaker test
m17> set qrz_user N0CALL       # also qrz_pass, qrz_key
m17> qrz W1AW                 # look up a callsign
m17> qrz log W1AW             # log a QSO now
m17> status
```

## Network

Only outgoing UDP is needed. The device links from an ephemeral port to the
reflector's port (17000, or 17002 for most VEX). It keeps the NAT mapping
open by answering the reflector's `PING` every few seconds, so nothing needs
forwarding. The hostfile and QRZ (`xmldata.qrz.com`, `logbook.qrz.com`) are
reached over HTTPS, as are this repository's GitHub releases for updates.

## Layout

```
main/
  app_main.c       startup sequence
  m17_proto.*      packet layouts, base-40 callsigns, CRC, TYPE field (no I/O)
  m17_client.*     reflector link, receive/transmit tasks, Codec 2, heard list
  m17_hosts.*      hostfile download and parse (HTTPS + cJSON)
  server_list.*    reflector lists on /data (or /sdcard/m17), hostfile merge
  xml.*            validated XML lists and backups via Expat
  file_store.*     recoverable file replacement
  settings.*       NVS-backed configuration
  qrz.*            QRZ XML lookups and Logbook uploads (one background task)
  console_cmds.*   serial REPL
  onboard.*        onboarding state shared by the screen and the web page
  web_config.c     setup hotspot and HTTP API (page in web/)
  ota.*            signed over-the-air updates from GitHub releases
  ota_logic.*      release tag parsing and version comparison (no I/O)
  ui*.c            LVGL screens: Wi-Fi, Account, Home, Chat, screensaver
  ui_oled.c        the Waveshare's OLED UI (timing rules in oled_logic.*)
  board*.c display*.c audio*.c sdcard*.c
                   per board: board.c/display.c/audio.c are the T-Display-P4,
                   *_tab5, *_tanmatsu, *_tdeck, *_wio_l2, *_cardputer_adv,
                   *_waveshare the others (CMakeLists.txt picks them)
  ptt*.c keys_*.c  push-to-talk buttons and physical keyboards
  board.h          pins and names for every board
  usb_audio.*      USB headset (UAC host)
  net_wifi.*       ESP-Hosted Wi-Fi, SNTP
  sdcard.*         microSD at /sdcard (sdcard_none.c: boards without one)
linux/             the CardputerZero app: ESP-IDF shims, *_cp0.c HAL, packaging
components/codec2  Codec 2 3200/1600 (LGPL-2.1, see below)
third_party/esp_hosted  ESP-Hosted fork (submodule)
tests/             host unit tests (compiled with the system C compiler)
```

## Tests

```bash
cd tests && python3 -m unittest discover -s .
```

The tests compile parts of the firmware on the host with AddressSanitizer
and UBSan. They cover:

- the M17 protocol: base-40 reference vectors, CRC, frame round trip, callsign
  rules
- storage and backups
- web authentication and the web page
- the UI flows
- OTA release tag parsing and version comparison
- USB audio
- the Waveshare OLED UI's button and screen timing rules
- the CardputerZero's keys (these run inside the Linux build container)

## Credits and licences

- **scheff-m17** is GPL-3.0 (see `LICENSE`).
- **Codec 2** is by David Rowe. The version here is the trimmed C++ port by
  Thomas A. Early N7TAE from
  [mvoice](https://github.com/n7tae/mvoice) (commit c39f91e). It is licensed
  under the GNU LGPL 2.1; see `components/codec2/COPYING`.
- **The M17 reflector protocol** follows
  [mrefd's packet description](https://github.com/n7tae/mrefd/blob/master/Packet-Description.md).
- **The reflector hostfile** is published by the M17 Project under CC-BY-4.0
  and is downloaded at runtime, not shipped.
- **Board support** comes from scheff-zello and scheff-echolink, with
  M5Stack's BSP and M5Unified/M5GFX (Tab5, Cardputer-Adv), LilyGO's examples
  (T-Display-P4, T-Deck), badge.team's badge-bsp (Tanmatsu), Seeed's (Wio
  Tracker L2) and Waveshare's (ESP32-S3-LR1121-OLED) board documentation.
