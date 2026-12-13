# FLASHING.md — Getting the Firmware onto the XIAO ESP32C6

Three routes, easiest first:

| Route | Needs | For |
|---|---|---|
| **[Web flashing](#1-web-flashing-1-click)** | Chrome or Edge, a USB cable | **XIAO ESP32C6 only.** No toolchain, no IDE, no drivers |
| **[PlatformIO](#2-platformio-from-source)** | VS Code + PlatformIO | Anyone changing `config.h` or the K803 commands |
| **[esptool](#3-esptool-manual)** | Python + esptool | CI, scripted installs, awkward setups |

- [Web flashing (1-click)](#1-web-flashing-1-click)
- [PlatformIO (from source)](#2-platformio-from-source)
- [esptool (manual)](#3-esptool-manual)
- [First boot — what a good log looks like](#first-boot--what-a-good-log-looks-like)
- [Publishing your own installer page (maintainers)](#publishing-your-own-installer-page-maintainers)
- [Troubleshooting](#troubleshooting)

---

## 1. Web flashing (1-click)

### ▶ [https://alkssav.github.io/ESP_RTK_ROVER/install/](https://alkssav.github.io/ESP_RTK_ROVER/install/)

[ESP Web Tools](https://esphome.github.io/esp-web-tools/) drives the ESP32 ROM bootloader
straight from the browser over Web Serial. No Arduino IDE, no PlatformIO, and the XIAO's
native USB needs no driver at all.

### Requirements

| | |
|---|---|
| Browser | **Chrome or Edge, desktop, version 89+**. Any Chromium-based browser with Web Serial |
| Not supported | Safari, Firefox (no Web Serial) |
| Page | Must be served over **HTTPS** (or `localhost`) |
| Cable | A **data** USB cable. Charge-only cables enumerate nothing and are a classic time sink |

### Steps

1. Open **[the installer](https://alkssav.github.io/ESP_RTK_ROVER/install/)**.
2. Plug the XIAO into USB-C. **Disconnect the receiver wiring first** — flash it standalone.
3. Click **Connect**.
4. Choose the serial port in the browser's dialog — `USB JTAG/serial debug unit` or similar.
5. Click **Install**, confirm the erase prompt, and wait ~1–2 minutes.
6. When it finishes, click **Logs & Console** to watch the first boot at 115200.

### If the board is not detected

Put it into download mode by hand:

| Board | How |
|---|---|
| XIAO ESP32-C6 | Hold **BOOT (B)**, tap **RESET (R)**, release **BOOT** |

Then click **Connect** again. Some clones need this every time; that is normal for boards
without the auto-reset transistor pair.

---

## 2. PlatformIO (from source)

The route to take the moment you want to change a pin, the device name, the NMEA rate, or the
K803 command sequence.

### Setup

1. Install [VS Code](https://code.visualstudio.com/), then the **PlatformIO IDE** extension.
2. Clone and open the project:

   ```powershell
   git clone https://github.com/AlksSAV/ESP_RTK_ROVER.git
   cd ESP_RTK_ROVER
   code .
   ```

First build downloads the toolchain, the [pioarduino](https://github.com/pioarduino/platform-espressif32)
ESP32 platform (Arduino core 3.x, required for the C6) and NimBLE. Expect a few minutes once.

### Build and upload

```powershell
pio run -t upload    # XIAO ESP32C6, BLE (default env)
pio run              # build only
pio run -t clean     # clean
pio run -t erase     # full chip erase
pio device list      # find the port
pio device monitor   # console @ 115200
pio device monitor -p COM7   # ...on a specific port
```

### Build environments

| Environment | Receiver | What it does |
|---|---|---|
| `xiao_esp32c6_ble` | ComNav K803 | **Default.** BLE + Wi-Fi AP, K803 configured over ASCII at boot |
| `xiao_esp32c6_f9p` | u-blox ZED-F9P / ZED-X20P | Same bridge, UBX receiver init instead of the ComNav command set. The configuration path (classic CFG-* vs CFG-VALSET) is picked at boot |
| `xiao_esp32c6_um980` | Unicore UM980 | Same bridge, Unicore ASCII receiver init: baud probed with `VERSION`, port moved to `GNSS_BAUD`, logs cleared, rover mode re-asserted, NMEA at 1 Hz |
| `xiao_esp32c6_sim` | none | The firmware generates its own NMEA at 1 Hz. Bench-only |

For a **u-blox ZED-F9P or ZED-X20P** receiver, build the F9P environment instead — same firmware,
UBX receiver init instead of the ComNav ASCII sequence. One image drives both generations: F9P
(HPG 1.51) through the classic `CFG-*` messages, X20P (HPG 2.10) through `CFG-VALSET` keys:

```powershell
pio run -e xiao_esp32c6_f9p -t upload
```

For a **Unicore UM980** receiver, build the UM980 environment — the ESP32 configures the chip over
its own ASCII command set. Check `GNSS_UM980_PORT` in `src/config.h` first: a UM980 has COM1, COM2
and COM3, and COM3 is the module's own USB connector:

```powershell
pio run -e xiao_esp32c6_um980 -t upload
```

For a **link test with no receiver wired at all** (`nmea_sim.cpp` reports a fixed position with
GGA quality 4, so BLE, the Wi-Fi AP, a GIS app and the status LED — steady green — can all be
verified on a desk):

```powershell
pio run -e xiao_esp32c6_sim -t upload
```

> ⚠️ **Never ship the sim image.** The position it reports was invented by the firmware, not
> measured by a receiver.

The monitor is configured with `esp32_exception_decoder` and timestamps, so a crash gives you
a decoded backtrace rather than raw addresses.

### Things worth changing in `src/config.h`

| Setting | Why you would touch it |
|---|---|
| `GNSS_BAUD` | The receiver's UART is not at 115200 |
| `LINK_DEVICE_NAME` | You run more than one rover |
| `GNSS_CMD_PORT` | Which receiver port the ESP32 is wired to — `COM3` on this board. `LOG`/`INTERFACEMODE` name that port; getting it wrong means commands that are accepted but configure a port nothing listens to |
| `GNSS_INIT_K803` | Set `0` for an already-configured or non-ComNav receiver |
| `GNSS_INIT_UBX` | `1` for a u-blox F9P or X20P (set by the `xiao_esp32c6_f9p` env) |
| `GNSS_INIT_UM980` | `1` for a Unicore UM980 (set by the `xiao_esp32c6_um980` env) |
| `GNSS_UM980_PORT` | Which UM980 port the ESP32 is wired to — `COM1` by default, `COM3` is the module's own USB connector. Every log command names it |
| `GNSS_UBX_DYNMODEL` | F9P dynamic model: 3 pedestrian (default), 0 portable, 2 stationary |
| `USE_PPS` | `1` only together with a wire on `PIN_PPS`; a floating pin counts noise and the stats line then reports a fake pulse rate |
| `USE_WIFI_AP` | `0` for BLE only |
| `BLE_TX_POWER_DBM` | More BLE range, at the cost of current |
| `DEBUG_USB` | Set `0` to silence the console |

Pins come from `platformio.ini` and override the `config.h` defaults — change them there, not
in the header.

---

## 3. esptool (manual)

```powershell
pip install esptool
```

### Flash offsets

| Chip | Bootloader | Partitions | boot_app0 | Application |
|---|---|---|---|---|
| ESP32-C6 (XIAO) | `0x0` | `0x8000` | `0xe000` | `0x10000` |

The bootloader offset differs by chip generation. Getting it wrong gives you a board that
never leaves the ROM loader.

### Flash the artifacts a PlatformIO build produced

```powershell
esptool --chip esp32c6 --port COM7 --baud 921600 write_flash -z `
  0x0     .pio/build/xiao_esp32c6_ble/bootloader.bin `
  0x8000  .pio/build/xiao_esp32c6_ble/partitions.bin `
  0x10000 .pio/build/xiao_esp32c6_ble/firmware.bin
```

`boot_app0.bin` ships with the Arduino framework package
(`~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin`) and is
only needed for OTA-capable layouts.

Erase everything:

```powershell
esptool --chip esp32c6 --port COM7 erase_flash
```

> esptool v5 renamed some subcommands to hyphenated forms (`write-flash`, `erase-flash`,
> `merge-bin`). If a command is rejected, try the other spelling.

---

## First boot — what a good log looks like

Open the console at **115200**. On a XIAO you may need to reconnect after flashing — native
USB re-enumerates.

### Normal boot (all commands accepted)

```
[GNSS] K803 rover init on COM3
[>] INTERFACEMODE COMPASS COMPASS ON
[<] $command,INTERFACEMODE COMPASS COMPASS ON,response: OK*…
[>] LOG VERSION
[<] #VERSIONA,…,"K803",…
[>] UNLOGALL COM3
[<] $command,UNLOGALL COM3,response: OK*…
…
[>] INTERFACEMODE COM3 AUTO NMEA ON
[<] $command,INTERFACEMODE COM3 AUTO NMEA ON,response: OK*…
[GNSS] init done - COM3 is in RTCM auto-detect mode
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 115200 (RX=GPIO17, TX=GPIO16)
[STAT] BLE waiting  up 0 B/s (0)  down 0 B/s (0)
```

### Warning (some commands rejected)

```
[GNSS] K803 rover init on COM3
…
[>] SET APPSCENE Survey
[<] Error! Invalid key word!
    ^^ REJECTED: SET APPSCENE Survey
…
[GNSS] init done with 1 REJECTED command(s)
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 115200 (RX=GPIO17, TX=GPIO16) - init WARN (rejected=1, noReply=0)
[STAT] BLE waiting  up 0 B/s (0)  down 0 B/s (0)  GNSS WARN rejected=1
```

### No reply (receiver not answering)

```
[GNSS] K803 rover init on COM3
[>] INTERFACEMODE COMPASS COMPASS ON
[<] (no response)
[>] LOG VERSION
[<] (no response)
[GNSS] NO REPLY - receiver not answering, init aborted
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 115200 (RX=GPIO17, TX=GPIO16) - init NO REPLY (receiver not answering)
[STAT] BLE waiting  up 0 B/s (0)  down 0 B/s (0)  GNSS NO REPLY
```

### Watchdog reset (previous run hung)

If the board reboots on its own after sitting in the field, it likely hit the task
watchdog — a 5-second timer that forces a restart when `loop()` stops returning.

```
[SYS] previous run ended by watchdog reset (loop() hung)
[GNSS] K803 rover init on COM3
…
[GNSS] init done - COM3 is in RTCM auto-detect mode
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 115200 (RX=GPIO17, TX=GPIO16)
[STAT] BLE linked  up 512 B/s (12345)  down 240 B/s (6789)
```

This is the correct recovery: the board comes back online without any human intervention.
Check the boot log for `GNSS NO REPLY` or `WARN` if the receiver is still not responding.

**Reading it:**

| Line | Means |
|---|---|
| `[>]` / `[<]` | Command sent / receiver's reply |
| `[<] (no response)` on **every** init line | Wiring, power or baud — the receiver is not talking. [HARDWARE.md](HARDWARE.md#bench-test-before-you-go-out) |
| `^^ REJECTED: …` | Link is fine, that specific command is unsupported. [COMMANDS.md](COMMANDS.md) |
| `[SYS] … - init WARN` | One or more commands were rejected — the receiver may still be in base mode. Check which command. |
| `[SYS] … - init NO REPLY` | Nothing answered on the UART. Check wiring, power, baud. |
| `[SYS] watchdog …` | Task watchdog is active and protecting `loop()` |
| `[SYS] previous run ended by watchdog reset` | `loop()` hung last time; the TWDT forced a reboot |
| `[STAT] …  GNSS WARN rejected=N` | Persistent warning visible every stats cycle |
| `[STAT] …  GNSS NO REPLY` | Persistent warning — receiver not communicating |
| `[STAT] … up 512 B/s` | Receiver is streaming **and** a phone is linked |
| `[STAT] … down 240 B/s` | RTCM corrections are reaching the receiver |

The whole init takes about **13 seconds** before Bluetooth comes up. That is expected — 18
commands at 600 ms each, plus a 2 s preamble (19 with `USE_PPS` on). Commands that get no answer
are retried (up to two attempts for `UNLOGALL COM3` and `SET APPSCENE Survey`), so a receiver that
answers slowly can push this higher. If the receiver does not answer `LOG VERSION`, the sequence
aborts early and the bridge comes up after ~2 s instead.

Three silenced commands are treated as a dead link, not as bad luck: the result is reported
as `init NO REPLY` rather than `WARN`, because everything after the point where the receiver
went quiet never got configured.

### Same thing on a u-blox F9P / X20P

UBX has no ASCII transcript, so the log is shorter — the interesting part is the config path, the
per-message ACK line and the final verdict:

```
[GNSS] u-blox rover init (UBX)
[GNSS] receiver answered at 115200 baud
[UBX] receiver firmware: …
[GNSS] config path: classic CFG-* (fw …, PROTVER 27.50)
[GNSS] UART1 at 115200 baud: UBX+RTCM3 in, UBX+NMEA out
[UBX] CFG-RATE                 ACK
[UBX] CFG-NAV5                 ACK
[UBX] CFG-TMODE3               NAK
[UBX] VALSET TMODE=0           ACK
[UBX] VALSET ANT-VOLTCTRL      ACK
[UBX] VALSET save              ACK
[GNSS] init done - u-blox is a 1 Hz RTK rover at 115200 baud
```

On an X20P the same boot reports `config path: CFG-VALSET keys (fw …, PROTVER 50.11)` and the
per-message lines become the key batches — `VALSET UART1`, `VALSET RATE/NAV`, `VALSET NMEA`,
`VALSET TMODE/ANT`, `VALSET save`. A batch is one ACK for all its keys; when it is NAKed the
firmware replays it key by key, so the log names the offending item (`VALSET NMEA[3] NAK`).

`no answer` instead of `ACK` means the frame was never accepted; `NAK` means the receiver
understood it and refused the content. The `CFG-TMODE3` NAK is expected on HPG 1.50+ and is not
counted as a fault — the VALSET that follows is what clears base mode. `init done with N rejected
message(s)` is the count that matters. A `CFG-PRT` (or `VALSET UART1`) that does not land shows up
as `UART1 could not be configured, staying at …` — the port then keeps whatever masks were in it,
which is how a receiver that answers every ping can still stream nothing.

> The init sequence runs before the link starts on purpose: the receiver echoes its replies,
> and a phone that connected early would otherwise be fed the entire command transcript as if
> it were NMEA.

---

## Publishing your own installer page (maintainers)

ESP Web Tools wants one **merged** binary plus a small JSON manifest, served over HTTPS.
This repo publishes two, one per receiver, both for the same board: the ComNav K803 build and
the u-blox ZED-F9P build. Everything lives in `install/`.

### 1. Build

```powershell
pio run -e xiao_esp32c6_ble -e xiao_esp32c6_f9p
```

### 2. Take the merged images

PlatformIO already produces one per environment — no `esptool merge_bin` step needed:

```powershell
copy .pio\build\xiao_esp32c6_ble\firmware.factory.bin install\firmware\xiao-c6-ble.bin
copy .pio\build\xiao_esp32c6_f9p\firmware.factory.bin install\firmware\xiao-c6-f9p.bin
```

`firmware.factory.bin` is bootloader + partition table + application pre-merged, flashable at
offset `0`. Verify both before publishing: **byte 0 must be `0xE9`** on the C6, because its
bootloader lives at `0x0`.

```powershell
'0x{0:X2}' -f [System.IO.File]::ReadAllBytes('install\firmware\xiao-c6-ble.bin')[0]
'0x{0:X2}' -f [System.IO.File]::ReadAllBytes('install\firmware\xiao-c6-f9p.bin')[0]
```

`tools/inspect_firmware.py` checks both images at once — magic byte, the dashboard embedded
byte for byte, and that each copy in `install/firmware/` matches the build it came from. Run it
before committing; it exits non-zero when any image is stale.

### 3. Manifests

One manifest per image. `install/manifest-xiao-c6-ble.json`:

```json
{
  "name": "ESP_RTK_ROVER · Seeed Studio XIAO ESP32C6 (BLE)",
  "version": "1.0.0",
  "new_install_prompt_erase": true,
  "builds": [
    {
      "chipFamily": "ESP32-C6",
      "parts": [{ "path": "firmware/xiao-c6-ble.bin", "offset": 0 }]
    }
  ]
}
```

`new_install_prompt_erase: true` offers a full erase on first install — worth keeping, since
it clears whatever partition layout the board arrived with.

> If your esp-web-tools version rejects `"ESP32-C6"`, upgrade it. C6 support arrived with
> newer esptool-js releases.

### 4. Installer page

`install/index.html`:

```html
<script type="module"
        src="https://unpkg.com/esp-web-tools@10/dist/web/install-button.js?module"></script>

<esp-web-install-button manifest="manifest-xiao-c6-ble.json">
  <span slot="unsupported">Use Chrome or Edge on desktop.</span>
  <span slot="not-allowed">This page must be served over HTTPS.</span>
</esp-web-install-button>

<esp-web-install-button manifest="manifest-xiao-c6-f9p.json">
  <span slot="unsupported">Use Chrome or Edge on desktop.</span>
  <span slot="not-allowed">This page must be served over HTTPS.</span>
</esp-web-install-button>
```

The `unsupported` and `not-allowed` slots are worth filling in — without them, Safari and
Firefox users see a button that simply does nothing.

> **Publish one board, not five.** The image is keyed to a specific chip *and* a specific
> pinout. The XIAO ESP32C6 is a single, known, unambiguous board, so a prebuilt image is
> safe. Both images here are for that one board and differ only in how the receiver is
> configured at boot, so the page asks for the **receiver**, not for the board.

### 5. Publish

GitHub Pages is already serving this repo from **`main` / root**, so committing the
`install/` folder is all it takes — the installer lands at
`https://alkssav.github.io/ESP_RTK_ROVER/install/`, alongside the
[dashboard](https://alkssav.github.io/ESP_RTK_ROVER/web/rtk-monitor.html).

Serve the manifest and the `.bin` from the **same origin** as the page, or configure CORS.
Bump `version` in **both** manifests on every release so returning users are offered the update.

### 6. Tag and publish the release

The installer page is the *how*; a GitHub Release is the *what* — a pinned, downloadable copy of
the two images with notes describing them. Tag the commit that holds the images, not an earlier
one, so the release and the installer cannot drift apart:

```powershell
git tag -fa v1.0.0 -m "ESP_RTK_ROVER 1.0.0"
git push origin main v1.0.0

gh release create v1.0.0 `
  install/firmware/xiao-c6-ble.bin `
  install/firmware/xiao-c6-f9p.bin `
  --title "ESP_RTK_ROVER v1.0.0" --notes-file RELEASE_NOTES.md
```

Both `.bin` files are attached to the release **and** stay in `install/firmware/`: the page flashes
from the repository, the release assets are what someone downloading a known-good image uses.
Keep the release note's version, the tag and the two manifests' `"version"` in step — the browser
installer offers an update by comparing its own version against the manifest.

---

## Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| No port in the browser's dialog | Charge-only cable, board not in download mode | Swap the cable first — it is usually the cable. Then manual boot mode |
| `Failed to connect: No serial data received` | Not in download mode | Hold BOOT, tap RESET, release BOOT, retry |
| `A fatal error occurred: MD5 of file does not match` | Bad cable or a flaky hub | Short cable, direct port, drop the baud to 115200 |
| Flash succeeds, board boot-loops | Wrong bootloader offset | Full erase, then reflash. C6 = `0x0` |
| `invalid header: 0xffffffff`, `TG0WDT_SYS_RESET` **with the GNSS attached** | **Power sag, not firmware** | [HARDWARE.md → Power](HARDWARE.md#power) |
| Console silent on a XIAO | Native USB re-enumerates after flashing | Reopen the monitor. The firmware waits up to 1.5 s for the host at boot |
| Console prints garbage | Baud mismatch | 115200 |
| `[<] (no response)` on every init line | GNSS not connected, wrong baud, TX/RX swapped | [HARDWARE.md](HARDWARE.md#connections) |
| `[SYS] init NO REPLY` | No answer from the receiver on any command | Same as above — check wiring, power, baud |
| `[SYS] init WARN` / `[STAT] GNSS WARN` | Some commands rejected — receiver may be in wrong mode | Check which command was rejected in the boot log |
| `[GNSS] NO REPLY - N command(s) unanswered` (not the early abort) | The link died **mid-sequence**: replies stopped after some commands landed | A half-configured unit streams NMEA but never fixes. Reseat the UART connector, check the receiver's power under load |
| Board reboots by itself in the field | `loop()` hung; the task watchdog forced a restart | Look for `previous run ended by watchdog reset` at the next boot. A one-off is recovered; repeated ones point to a power or BLE-range problem |
| Board fine on USB, dies when the GNSS is plugged in | Shared power rail | Separate supply, share only GND |

**Bisecting a hardware problem:** flash and verify the board **standalone** first. Only then
add GND, then VCC, then the data lines — one at a time. Whichever step breaks it names the
culprit.

---

Next: back to the **[README](README.md)** for pairing and app setup, or
**[COMMANDS.md](COMMANDS.md)** to change what the receiver outputs.