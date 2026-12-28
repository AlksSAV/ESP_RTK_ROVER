# ESP_RTK_ROVER

**A DIY centimetre-accurate GNSS rover — one firmware, several multi-band receivers.**

<p align="center">
  <a href="web/rtk-monitor.html">🛰️ Live Dashboard</a> ·
  <a href="HARDWARE.md">🔧 Hardware</a> ·
  <a href="COMMANDS.md">📡 K803 Commands</a> ·
  <a href="FLASHING.md">📖 Flashing</a>
</p>

---

## What it is

A **Seeed Studio XIAO ESP32C6** paired with a multi-band GNSS/RTK receiver board and an external
antenna, turned into a BLE RTK rover that any mobile GIS app can talk to.

The bridge is **receiver-agnostic**: the firmware configures whichever receiver is attached over
its own protocol at boot, then passes bytes both ways. The same board, wiring and phone apps work
with a **ComNav K803**, a **u-blox ZED-F9P / X20P**, a **Unicore UM960 / UM980** or a **Unicore
UM982** with two antennas.

```
  phone  (NTRIP client + GIS app)
    │   RTCM3 down  ·  NMEA up
    │   Bluetooth LE
  XIAO ESP32C6
    │   UART 230400
  GNSS receiver  ──  external antenna on the pole
```

The firmware:

- **puts the receiver into a known rover configuration on every boot** — no laptop before a survey
- **passes bytes both ways, transparently** — NMEA up, RTCM3 corrections down
- **speaks BLE** (Nordic UART Service, works on iOS and Android)
- **can also broadcast a Wi-Fi AP** with a WebSocket that serves the same dashboard in any
  browser (Safari on iPhone included)
- **updates its firmware over Wi-Fi** тАФ upload a new `firmware.bin` from the dashboard, no
  USB cable needed
- **reports the battery pack voltage and charge estimate** тАФ a 1S LiPo through a 1:2 divider
  on the XIAO ADC, shown in the dashboard and the `[STAT]` line
- **can show live status on a 128x64 I2C OLED** (SH1106 / SSD1306) — fix, link, receiver
  init result, battery and NTRIP state
- **can stream NMEA out of its own USB-C port** тАФ the port is a COM port on the PC
  (`COMx` / `/dev/ttyACM0`), so u-center, QGIS or an NTRIP client read the rover like any
  other receiver; toggle in the dashboard, applied at boot
- **ships a browser dashboard** for live diagnostics

---

## ⚠️ This is a DIY device, not a survey instrument

Read this before using it for anything that matters.

- **No calibration of your own.** The BT-800D has published phase-centre figures, but the
  receiver does not apply them: heights carry a constant offset (the antenna's own phase
  centre plus whatever is between the mount and the ground). It is the same offset on every
  point, so relative work is fine and absolute height is not verified.
- **No certification.** No type approval, no conformity assessment, no traceability to a
  national standard.
- **No integrity monitoring.** Commercial receivers add interference detection, multipath
  mitigation and integrity checking. This has none. **A false fix looks exactly like a good
  one.**
- **No support.** If it gives you a wrong answer, there is nobody to call. That, more than the
  silicon, is what the expensive units are really selling.

**Do not use it for:** cadastral or land-registry work, legal boundaries, construction
setting-out, aviation, marine navigation, or anything where a wrong position hurts someone.

Use at your own risk.

---

## Hardware

| Item |
|---|
| A multi-band GNSS/RTK receiver board — **ComNav K803**, **u-blox ZED-F9P / X20P**, **Unicore UM960 / UM980** or **Unicore UM982** |
| [Seeed Studio XIAO ESP32C6](https://www.seeedstudio.com/Seeed-Studio-XIAO-ESP32C6-p-5884.html) |
| **Beitian BT-800D** antenna, on the pole above the electronics |
| USB power bank, wire, heat-shrink |

Four wires between the receiver and the ESP32:

| Receiver board | XIAO ESP32C6 | Note |
|---|---|---|
| **GNSS TX** | `D7` / GPIO17 | ESP32 RX ← receiver TX |
| **GNSS RX** | `D6` / GPIO16 | ESP32 TX → receiver RX |
| **GND** | `GND` | Mandatory common ground |
| **5 V** | `5V` | VBUS passthrough from USB-C |

TX and RX cross over. If you get no data, swap those two first.

> ⚠️ **Power the receiver properly.** It pulls 150–300 mA, plus the antenna's LNA. Feeding it
> from a 3.3 V regulator causes boot loops that look like corrupted firmware.
> See [HARDWARE.md → Power](HARDWARE.md#power).

> ⚠️ **You own the antenna now.** With an OEM board and a separate antenna there is no
> designer hiding your mistakes: check the antenna's frequency coverage, whether it is active
> and what voltage its LNA wants, and give it a real ground plane.
> See [HARDWARE.md → Antenna](HARDWARE.md#antenna).

Pinout, power, antenna and housing: **[HARDWARE.md](HARDWARE.md)**

### Supported receivers

**One image configures any of them.** At boot the ESP32 scans the UART at the standard rates and
probes every protocol on each one — a u-blox answers `MON-VER` with a valid UBX frame, a Unicore
answers `VERSION` with its `#VERSION` banner, a ComNav answers `LOG VERSION` with its `<VERSION` /
`GPSCARD` record. The first protocol that speaks is configured; the rest of the boot log says which
one was found. No build flags, no laptop, no u-center.

| Receiver | Boot protocol | Detected by |
|---|---|---|
| **ComNav K803** | ComNav ASCII (`INTERFACEMODE`, `LOG`) | `<VERSION` / `GPSCARD` in the `LOG VERSION` answer |
| **u-blox ZED-F9P / ZED-X20P** | UBX (`CFG-*` / `CFG-VALSET`) | a checksum-verified `MON-VER` frame |
| **Unicore UM960 / UM980** | Unicore ASCII | `#VERSION` banner |
| **Unicore UM982** (two antennas) | Unicore ASCII + heading mode | `#VERSION` banner naming UM982 |

**ComNav K803** — the ESP32 drives it over ComNav ASCII: `INTERFACEMODE` puts the port into RTCM
auto-detect, `LOG`/`UNLOG` set the NMEA output, `SAVECONFIG` persists it. Full command reference in
[COMMANDS.md](COMMANDS.md).

**u-blox ZED-F9P / ZED-X20P** — configured over UBX, no u-center, no laptop. One path covers both
generations and the choice is made at boot by probing: F9P (HPG 1.51) uses the classic
`CFG-PRT/RATE/NAV5/MSG/TP5/TMODE3` messages; X20P (HPG 2.10) dropped them, so every setting goes
through `CFG-VALSET` keys. The boot log prints which path was taken. It sets a 1 Hz rover with a
carried-pole dynamic model, powers the active antenna, and clears any leftover base-station TMODE.

**Unicore UM960 / UM980** — configured over the Unicore ASCII command set: `VERSION` finds the
baud, the port moves to the configured baud, `UNLOG` clears the stream, `MODE ROVER` clears a base
setting, and NMEA starts at 1 Hz. RTCM3 corrections need no setup — the receiver identifies the
format on its own.

> ✅ **The single-antenna Unicore sequence is verified on a real UM960** (R4.10Build11147,
> command manual V2 EN R1.16): `UNLOG`, `MODE ROVER`, GGA/RMC/GSV/GST/GSA/VTG/ZDA at 1–10 Hz,
> `BESTNAVA` and `CONFIG PPS …` are all accepted, and `GPTHS` / `GPHPR` are the only ones
> refused — they belong to the dual-antenna UM982 and are not sent to a UM960 / UM980. The syntax
> is taken from the Unicore N4 Reference Commands Manual (V2 EN R1.13) and from what a shipped
> UM980 was measured to answer.

**Unicore UM982** — the same Unicore ASCII sequence, plus the two-antenna heading engine. The
banner decides the model, so no separate build is needed: on a UM982 the firmware sends
`MODE HEADING2 FIXLENGTH`, where the receiver measures the baseline between **ANT1** (master) and
**ANT2** (slave) and streams the angle as standard NMEA `$GNTHS` plus `$GNHPR` with pitch and roll.
The dashboard grows an **Attitude** card as soon as those sentences arrive.

Heading is measured from **true north to the ANT1 → ANT2 baseline**, clockwise, so which antenna
sits in front defines what "0°" means. Mount the pair the same way every time and note it down —
[HARDWARE.md → Two antennas](HARDWARE.md#two-antennas-um982).

> ⚠️ **Heading needs a fix on both antennas and a resolved baseline.** With no corrections the
> receiver still reports a heading, but `$GNHPR`'s quality field says `single` rather than
> `rtk fixed`, and the number wanders. Treat it as a direction of travel aid, not as a
> surveyed azimuth.

> ⚠️ **The UM982 sequence has not been run against a real unit either.** It is the UM980 sequence
> plus `MODE HEADING2 FIXLENGTH`, `GPTHS` and `GPHPR`, all quoted from the same manual; the boot
> log prints the receiver's own `MODE` answer, which is where the heading mode gets confirmed.

### Receiver settings live in NVS

The protocol, the target baud, the receiver port, the NMEA rate, the UM982 baseline and the pole
length are stored in flash and edited from the dashboard (**Receiver** tab at
`http://192.168.4.1/`) — no reflash needed.

| Setting | Default | Meaning |
|---|---|---|
| Protocol | `Auto-detect` | Force one protocol instead of probing, e.g. when a board is wired to a known receiver |
| UART baud | `230400` | The rate the receiver is configured to. The boot scan still finds it at any other rate and moves it here |
| Receiver port | family default | `COM3` for a ComNav, `COM1` for a Unicore. Every log command names it, so a wrong value means commands that are accepted but configure a port nothing listens to. Empty = the family default |
| Rate | `1 Hz` | Navigation and NMEA rate: `1`, `2`, `5` or `10` Hz. GGA, GSA, RMC and VTG follow it, as does the native engine log (`UBX-NAV-PVT`, `BESTPOSA`, `BESTNAVA`); GST and ZDA stay at 1 Hz, and GSV is asked for once every 5 seconds (0.2 Hz) — a GSV frame is duplicated per constellation and only feeds the satellite list, so at the navigation rate it would dominate the UART |
| UM982 baseline (cm) | `0` | Measured distance between the two antenna phase centres. `0` lets the receiver measure it itself |
| Pole length (cm) | `0` | UM982 tilt compensation: the distance from the ANT1 phase centre down the pole to the ground point. `0` turns the recomputation off |

Settings are applied on the next boot; the boot log prints what was detected, at which baud and at
which rate.

How the rate reaches each receiver: a u-blox gets `CFG-RATE` / `CFG-RATE-MEAS` in milliseconds plus
a `CFG-MSG` / `CFG-MSGOUT` rate per sentence; a ComNav gets `SET PVTFREQ` / `SET RTKFREQ` — which
it computes at 5 Hz by default, so a 1 Hz rover was discarding four fifths of its solutions — and
an `ONTIME` period per log; a Unicore gets the period as the rate argument of every NMEA log
(`0.5` / `0.2` / `0.1`) and of `BESTNAVA`. GSV is the exception everywhere: it is asked for once every 5 seconds
(`ONTIME 5`, period `5`, or a u-blox rate of `5 × rateHz` epochs), and a Unicore firmware that
refuses a period slower than 1 Hz falls back to 1 Hz.

---

## Flash it

```powershell
pio run -t upload    # XIAO ESP32C6, universal image (any supported receiver)
pio device monitor   # console @ 115200
```

The same image works with a ComNav K803, a u-blox F9P / X20P and a Unicore UM960 / UM980 / UM982 —
see [Supported receivers](#supported-receivers). Details: **[FLASHING.md](FLASHING.md)**

After the first flash, later updates do not need the cable: the **Receiver** tab of the dashboard
has a **Firmware update** card that uploads a new `firmware.bin` over the Wi-Fi AP and reboots
into it. See [FLASHING.md тЖТ OTA update over Wi-Fi](FLASHING.md#ota-update-over-wi-fi).

---

## USB port: console or NMEA output

The XIAO's USB-C connector is a USB-Serial-JTAG controller, so a PC sees the rover as a COM
port (`COMx` on Windows, `/dev/ttyACM0` on Linux). By default that port carries the debug
console: the boot log, the receiver init transcript and the `[STAT]` line every 5 s.

The **Receiver** tab of the dashboard has a **USB NMEA output** checkbox. With it ticked the
port streams the receiver's NMEA instead, and the console goes quiet:

- the boot log and `[STAT]` lines stop, so a reader sees nothing but sentences;
- the stream is the same uplink the phone gets over BLE and Wi-Fi, at the configured rate;
- the flag is stored in NVS and **applied at boot** тАФ the console has to be released before
  the first sentence is written, so after saving, reboot the rover.

The port has one owner at a time: it is either the console or the NMEA output, never both.
Corrections still come in over BLE, Wi-Fi or the on-board NTRIP client тАФ the USB port is
output-only.

To get the console back, untick the checkbox and reboot, or hold the board in bootloader and
flash a fresh image (NVS is not erased by a normal flash).

---

## Connect your phone

In **SW Maps** (Android / iOS):

1. **☰ → Bluetooth GNSS**
2. **Connection Mode**: `Bluetooth LE`
3. Pick `ESP32-RTK-XXXX`
4. **Instrument Model**: `Generic NMEA` — set **Instrument Height** to your pole length
5. **Connect**
6. **☰ → NTRIP Client** → your caster details → **Connect**
7. Wait for `SINGLE` → `FLOAT` → **`RTK FIX`**

Also works with **QField**, **Mergin Maps**, **Mapit GIS**.

Corrections come from your phone, not the ESP32 — the phone already has the internet connection.
Any NTRIP caster serving RTCM 3.x works.

> **Or skip the phone entirely:** the rover has an [on-board NTRIP client](#on-board-ntrip-client)
> that fetches corrections from a caster over Wi-Fi, so the phone is only needed for the GIS app.

> Note: SW Maps **subtracts** the instrument height from the elevation it stores. Enter your pole
> length and it records the ground point; leave it empty and it records the antenna.

### Live dashboard

**[Open the dashboard →](web/rtk-monitor.html)**

Two ways to get data:

1. **BLE (Web Bluetooth).** Chrome or Edge on desktop or Android. Connect to `ESP32-RTK-XXXX`
   and the dashboard auto-pairs via GATT.
2. **Wi-Fi AP.** The rover creates a hotspot `ESP32-RTK` (password `12345678`). Connect to it,
   open `http://192.168.4.1/` — the rover serves the dashboard itself. Works in **any browser**,
   including Safari on iPhone and Chrome on Android.

> **iOS Safari limitation:** Web Bluetooth is not implemented in Safari (or any iOS browser,
> because Apple requires all browsers to use WebKit). The Wi-Fi AP method works on iPhone.

One self-contained HTML file. Decodes the stream live: fix quality, position, σ values, DOPs,
correction age, and a raw NMEA log with checksum errors highlighted. On a dual-antenna receiver
(UM982) it also grows an **Attitude** card — heading, pitch and roll from `$GNTHS` / `$GNHPR`.
When the UM982's two antennas are mounted along the pole (ANT1 on top) and a pole length is set,
a **Pole base** card recomputes the antenna position onto the ground point from the attitude —
tilt compensation.
A **Sky view** card draws the satellites in view from the NMEA `GSV` sentences as a polar plot —
north up, zenith in the centre, one colour per constellation (GPS, GLONASS, Galileo, BeiDou,
QZSS, SBAS), marker size and opacity by C/N0 — with in-view, best and median C/N0 counters and a
per-constellation legend. A satellite seen on several signals (NMEA 4.11 signal ids) is one point
at its highest C/N0. GSV is asked for once every 5 s, so the card appears with the first cycle
and hides after three missed cycles (15 s).
The firmware also asks each receiver for its own quality message, so the dashboard shows the
engine's verdict rather than GGA's coarser quality digit: ComNav gets `LOG COM3 BESTPOSA ONTIME 1`
(`COM3` being the receiver port the ESP32 sits on — the **Receiver** tab setting) and the
**Engine verdict** card shows Pos type (`SINGLE` / `PSRDIFF` / `NARROW_FLOAT` / `NARROW_INT`) and
σ; Unicore gets `BESTNAVA 1` and is shown in the same card (`BESTNAVA` carries the same data
section after `;`); a u-blox gets `UBX-NAV-PVT` (binary, on the same UART as NMEA) and the card
shows fix type, `gnssFixOK`, `diffSoln`, `carrSoln`, satellites used, PDOP and σ. GGA remains the
fallback for receivers that do not send a native log.
Served by the rover itself the dashboard is split into three tabs — **Live** (position, height,
sky view, quality, attitude), **Receiver** (protocol, baud, port, rate, UM982 baseline, pole length, the
engine verdict and the raw NMEA log) and **NTRIP**. Nothing is uploaded anywhere — your position
stays in your browser.

<p align="center">
  <img src="media/swmaps-rtk-float.png" width="270" alt="SW Maps on iPhone showing RTK FLOAT 31(23), correction age 1.0 s and the rover position on the map">
  &nbsp;&nbsp;&nbsp;
  <img src="media/dashboard-ios-safari.png" width="270" alt="The rover dashboard in Safari on iPhone over the Wi-Fi AP at 192.168.4.1, showing RTK FLOAT, 12 satellites, HDOP 1.04 and the decoded position">
</p>

*SW Maps on iPhone: `RTK FLOAT 31(23)`, correction age 1.0 s, ΔH 1.10 m / ΔV 1.90 m. &nbsp;·&nbsp;
The dashboard in Safari over the Wi-Fi AP (`http://192.168.4.1/`): `RTK FLOAT`, 12 sats,
HDOP 1.04, correction age 1.0 s, base 0004, position decoded live.*

---

## On-board NTRIP client

The rover can fetch RTCM3 corrections from an NTRIP caster **by itself** — no phone needed for the
correction path. When enabled, the ESP32 connects to a Wi-Fi network with internet access (phone
hotspot, router, 4G modem), pulls the RTCM3 stream from the caster and feeds the receiver directly.

The phone is still useful for GIS software and for watching the dashboard, but the rover no longer
depends on it for RTK.

### Setup

1. Connect to the rover's Wi-Fi AP (`ESP32-RTK`) and open the dashboard (`http://192.168.4.1/`).
2. In the **NTRIP** card:
   - **Wi-Fi SSID / Password** — the network the rover should join (the one with internet).
   - **Host / Port / Mountpoint** — your NTRIP caster (e.g. ` caster.rtkservices.com`, `2101`, `AIO9`).
   - **Username / Password** — caster credentials, if required.
   - **GGA interval** — how often the rover uploads its position to the caster (seconds).
     `0` disables GGA upload. VRS mountpoints need it; plain RTCM casters usually do not.
3. Press **Save**. The rover reconnects to the new Wi-Fi and the NTRIP client restarts.

The client reconnects automatically if the caster drops the connection.

> ⚠️ **The rover now needs a Wi-Fi network with internet access.** Without it, the NTRIP client
> stays in `wifi down` state and no corrections arrive — the same as before this feature existed.

---

## Documentation

| | |
|---|---|
| **[HARDWARE.md](HARDWARE.md)** | The board, pinout, wiring, power, external antenna, housing |
| **[COMMANDS.md](COMMANDS.md)** | The ComNav K803 command set — base → rover, NMEA rates, recovery |
| **[FLASHING.md](FLASHING.md)** | PlatformIO, esptool, first boot log, troubleshooting |

Firmware layout: `src/main.cpp` moves bytes, `src/gnss_detect.cpp` identifies the receiver at
boot and dispatches to the right initializer, `src/gnss_settings.cpp` holds the NVS settings,
`src/gnss_init.cpp` configures the K803, `src/gnss_init_ubx.cpp` configures a u-blox F9P or X20P,
`src/gnss_init_um980.cpp` a Unicore UM960, a UM980 or a UM982 in dual-antenna heading mode,
`src/gnss_fix.cpp` parses GGA and drives the status display, `src/display.cpp` renders it on the
I2C OLED, `src/link_ble.cpp` implements the BLE transport,
`src/link_wifi.cpp` the Wi-Fi AP / WebSocket, the settings API and the OTA firmware upload, and
`src/ntrip_client.cpp` the on-board NTRIP client that fetches corrections from a caster over Wi-Fi
STA. The partition table (`partitions_ota_4MB.csv`) has two application slots so OTA can write the
inactive one.

---

## Bench tools

`tools/` holds scripts that interrogate the receiver from a PC — over USB-TTL with no ESP32 and
no phone, or through the rover's own WebSocket bridge.

### ComNav K803, over USB-TTL

| Script | What it does |
|---|---|
| `probe_k803.py` | passive listening + `LOG VERSION`, or arbitrary commands |
| `replay_boot.py` | replays `kCommands[]` exactly and prints an OK / WARN / NO REPLY verdict |
| `probe_interfacemode.py` | reads a port's `RxType`/`TxType` back, to find which `INTERFACEMODE` keeps NMEA flowing out |
| `test_saveconfig.py` | checks whether `SAVECONFIG` still lands after `INTERFACEMODE AUTO` |
| `test_autoparse.py` | tells "port does not parse ASCII" apart from "command not supported" |
| `test_ae.py` | walks `SET AE` and counts satellites |
| `test_ecutoff.py` | clears the elevation mask and watches `GPGSV` |
| `scan_spectrum.py` | L1/L5 spectrum scan through `SCANSPECTRUM` + `SPECTRUMB` |
| `ntrip_to_receiver.py` | streams RTCM3 from an NTRIP caster straight into the UART and watches GGA/BESTPOSA |

### u-blox ZED-F9P, over USB-TTL

| Script | What it does |
|---|---|
| `ubx_probe.py` | identity, ports and satellites; finds the baud the same way the firmware does |
| `ubx_diag.py` | antenna status through `MON-RF` plus `NAV-SAT` |
| `ubx_gnss.py` | which signal masks are enabled, read through `CFG-GNSS` (`CFG-VALGET` NAKs on HPG 1.51) |
| `ubx_init_check.py` | replays the firmware's F9P boot sequence and prints ACK / NAK per message |
| `ubx_nmea.py` | NMEA on the USB port, enabled in the RAM layer only — flash untouched |

### Through the rover itself

The bridge is byte-transparent, so these talk to the receiver over the rover's Wi-Fi AP with the
ESP32 in circuit — the one place the phone's correction path is real.

| Script | What it does |
|---|---|
| `ws_ubx.py` | sends UBX frames to the receiver and prints its answers |
| `ws_rtcm_check.py` | turns on `UBX-RXM-RTCM` and tallies the receiver's verdict per correction: used, ignored, or CRC failure |

### Firmware and docs

| Script | What it does |
|---|---|
| `check_links.py` | finds broken links and anchors between the markdown docs |
| `embed_html.py` | embeds `web/rtk-monitor.html` into `src/web_dashboard.h` (runs automatically via PlatformIO) |
| `test_dashboard.mjs` | runs the dashboard's script in node and asserts what it renders, no browser needed |

A receiver fault and a firmware fault look identical
from the phone — no NMEA, no fix. A **3.3 V USB-TTL adapter** removes the firmware from the
picture: the K803 speaks plain ASCII over UART and the F9P speaks UBX, so a PC can configure,
interrogate and measure either without the ESP32 in the way. See
**[tools/README.md](tools/README.md)** for wiring and usage.

---

## Field test results

Measured on the **ComNav K803** build with the BT-800D antenna — the reference chain.

| | |
|---|---|
| **Open sky (60 s)** | 17 sats, C/N0 median 33 dB-Hz, max 38 dB-Hz, HDOP 0.8, quality 1 |
| **RTCM path (150 s, 15.4 km)** | 136 epochs SINGLE → 16 epochs RTK FLOAT, GGA age 1.0 s |
| **Caster** | `pidt.net` mount 2307, MSM5 GPS/GLONASS/Galileo/BeiDou |
| **Antenna** | BT-800D without ground plane — C/N0 33–38 vs typical 45–52 |

The whole chain is verified: `INTERFACEMODE AUTO` → `0xD3` auto-detect → CRC-24Q → RTK engine
→ FLOAT. The limiting factor is the antenna's C/N0 without a ground plane, not the firmware.

---

## License

[MIT](LICENSE) — do what you like, credit appreciated, no warranty.