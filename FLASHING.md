# FLASHING.md — Getting the Firmware onto the XIAO ESP32C6

Two routes, easiest first:

| Route | Needs | For |
|---|---|---|
| **[PlatformIO](#1-platformio-from-source)** | VS Code + PlatformIO | Anyone changing `config.h` or the K803 commands |
| **[esptool](#2-esptool-manual)** | Python + esptool | CI, scripted installs, awkward setups |

- [PlatformIO (from source)](#1-platformio-from-source)
- [esptool (manual)](#2-esptool-manual)
- [OTA update over Wi-Fi](#ota-update-over-wi-fi)
- [First boot — what a good log looks like](#first-boot--what-a-good-log-looks-like)
- [Troubleshooting](#troubleshooting)

---

## 1. PlatformIO (from source)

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
| `xiao_esp32c6_ble` | any supported receiver | **Default.** BLE + Wi-Fi AP, universal rover image: the attached receiver is identified at boot and configured over its own protocol |
| `xiao_esp32c6_sim` | none | The firmware generates its own NMEA at 1 Hz. Bench-only |

There is one rover image, not one per receiver. At boot it scans the UART at the standard rates
and probes each protocol — u-blox (`MON-VER`), Unicore (`VERSION` banner), ComNav (`LOG VERSION`)
— and configures whichever answers. A UM982 is recognised by its banner and gets the dual-antenna
heading sequence; a UM960 / UM980 gets the plain rover sequence; the u-blox path (classic `CFG-*`
vs `CFG-VALSET`) is picked the same way.

For a **link test with no receiver wired at all** (`nmea_sim.cpp` reports a fixed position with
GGA quality 4, so BLE, the Wi-Fi AP, a GIS app and the status display - RTK FIXED - can all be
verified on a desk):

```powershell
pio run -e xiao_esp32c6_sim -t upload
```

> ⚠️ **Never ship the sim image.** The position it reports was invented by the firmware, not
> measured by a receiver.

The monitor is configured with `esp32_exception_decoder` and timestamps, so a crash gives you
a decoded backtrace rather than raw addresses.

### Receiver settings (dashboard, no reflash)

The protocol, the target baud, the receiver port, the UM982 baseline and the pole length are
stored in NVS and edited from the dashboard (**Receiver** card at `http://192.168.4.1/`). They are
applied on the next boot; the boot log prints what was detected.

| Setting | Default | Why you would touch it |
|---|---|---|
| Protocol | `Auto-detect` | Force one protocol when the board is wired to a known receiver |
| UART baud | `230400` | The rate the receiver should run at. The boot scan finds it at any rate and moves it here |
| Receiver port | family default | `COM3` for a ComNav, `COM1` for a Unicore. Every log command names it — a wrong value means commands that are accepted but configure a port nothing listens to. Empty = the family default |
| UM982 baseline (cm) | `0` | Measured distance between the two antenna phase centres. `0` lets the receiver measure it itself |
| Pole length (cm) | `0` | UM982 tilt compensation: the distance from the ANT1 phase centre down the pole to the ground point. `0` turns the recomputation off — see [HARDWARE.md → Two antennas](HARDWARE.md#two-antennas-um982) |

### Things worth changing in `src/config.h`

| Setting | Why you would touch it |
|---|---|
| `GNSS_BAUD` | Default target baud for a fresh board (the dashboard setting wins once it has been saved) |
| `LINK_DEVICE_NAME` | You run more than one rover |
| `GNSS_CMD_PORT` | Default ComNav receiver port when the NVS setting is empty — `COM3` on this board |
| `GNSS_UM980_PORT` | Default Unicore receiver port when the NVS setting is empty — `COM1` by default, `COM3` is the module's own USB connector |
| `GNSS_INIT_K803` | Set `0` to drop the ComNav protocol from a custom build |
| `GNSS_INIT_UBX` | Set `0` to drop the u-blox protocol from a custom build |
| `GNSS_INIT_UM980` | Set `0` to drop the Unicore protocol from a custom build |
| `GNSS_UM982_BASELINE_CM` | Default UM982 antenna baseline, in cm. `0` (default) lets the receiver measure it |
| `GNSS_POLE_LEN_CM` | Default pole length for UM982 tilt compensation, in cm. `0` (default) leaves it off |
| `GNSS_UBX_DYNMODEL` | F9P dynamic model: 3 pedestrian (default), 0 portable, 2 stationary |
| `USE_PPS` | `1` only together with a wire on `PIN_PPS`; a floating pin counts noise and the stats line then reports a fake pulse rate |
| `USE_WIFI_AP` | `0` for BLE only |
| `USE_NTRIP` | `1` for the on-board NTRIP client (default). Set `0` to disable it - the rover then only gets corrections from the phone |
| `USE_DISPLAY` | `0` to disable the I2C OLED status display |
| `DISPLAY_SSD1306` | `1` for an SSD1306 module; `0` (default) for SH1106 |
| `BLE_TX_POWER_DBM` | More BLE range, at the cost of current |
| `DEBUG_USB` | Set `0` to silence the console |

Pins come from `platformio.ini` and override the `config.h` defaults — change them there, not
in the header.

---

## 2. esptool (manual)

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
  0xe000  boot_app0.bin `
  0x10000 .pio/build/xiao_esp32c6_ble/firmware.bin
```

`boot_app0.bin` ships with the Arduino framework package
(`~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin`). It is
the initial `otadata` image: the partition table has two application slots (`ota_0`/`ota_1`),
and `boot_app0.bin` points the bootloader at the first one. PlatformIO includes it in
`firmware.factory.bin` automatically; flash it by hand only when writing the pieces yourself.
`partitions.bin` must be the OTA layout (`partitions_ota_4MB.csv`), or OTA uploads fail with
`Partition Could Not be Found`.

Erase everything:

```powershell
esptool --chip esp32c6 --port COM7 erase_flash
```

> esptool v5 renamed some subcommands to hyphenated forms (`write-flash`, `erase-flash`,
> `merge-bin`). If a command is rejected, try the other spelling.

If the board does not enumerate, put it into download mode by hand: hold **BOOT (B)**, tap
**RESET (R)**, release **BOOT**. Some XIAO clones need this every time.

---

## OTA update over Wi-Fi

Once the rover runs firmware built with the OTA partition table (the default), a new
`firmware.bin` can be uploaded without a USB cable.

1. Build the image with PlatformIO — `pio run` produces
   `.pio/build/xiao_esp32c6_ble/firmware.bin`.
2. Connect to the rover's Wi-Fi AP (`ESP32-RTK`, password `12345678`).
3. Open `http://192.168.4.1/` and go to the **Receiver** tab.
4. Under **Firmware update** choose the `.bin` file and press **Upload & reboot**.

The browser shows upload progress. On success the rover writes the image into the inactive OTA
slot, switches the boot partition and reboots into it — the dashboard drops for a few seconds
while the board restarts. A failed or interrupted upload leaves the running firmware untouched:
`Update` activates the new slot only after the whole image is written and its header checked.

The same multipart form from the command line:

```bash
curl -F "firmware=@.pio/build/xiao_esp32c6_ble/firmware.bin" http://192.168.4.1/api/ota
```

The partition table (`partitions_ota_4MB.csv`) gives each slot 1.94 MB and the image is about
1.5 MB, so there is room to grow. The OTA upload accepts only `multipart/form-data`; any other
POST is answered with `415`.

---

## First boot — what a good log looks like

Open the console at **115200**. On a XIAO you may need to reconnect after flashing — native
USB re-enumerates.

### Normal boot (all commands accepted)

```
[GNSS] rover init: protocol=auto, target baud=230400, port=default
[GNSS] detected ComNav at 230400 baud
[GNSS] ComNav rover init on COM3
[>] INTERFACEMODE COMPASS COMPASS ON
[<] $command,INTERFACEMODE COMPASS COMPASS ON,response: OK*…
[>] LOG VERSION
[<] #VERSIONA,…,"K803",…
[>] UNLOGALL COM3
[<] $command,UNLOGALL COM3,response: OK*…
…
[>] INTERFACEMODE COM3 AUTO NMEA ON
[<] $command,INTERFACEMODE COM3 AUTO NMEA ON,response: OK*…
[GNSS] init done - COM3 is in RTCM auto-detect mode at 230400 baud
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 230400 (RX=GPIO17, TX=GPIO16)
[STAT] BLE waiting  up 0 B/s (0)  down 0 B/s (0)
```

### Warning (some commands rejected)

```
[GNSS] rover init: protocol=auto, target baud=230400, port=default
[GNSS] detected ComNav at 230400 baud
[GNSS] ComNav rover init on COM3
…
[>] SET APPSCENE Survey
[<] Error! Invalid key word!
    ^^ REJECTED: SET APPSCENE Survey
…
[GNSS] init done with 1 REJECTED command(s)
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 230400 (RX=GPIO17, TX=GPIO16) - init WARN (rejected=1, noReply=0)
[STAT] BLE waiting  up 0 B/s (0)  down 0 B/s (0)  GNSS WARN rejected=1
```

### No reply (receiver not answering)

```
[GNSS] rover init: protocol=auto, target baud=230400, port=default
[GNSS] NO REPLY - no receiver answered on UART at any standard rate, UART returned to 230400 baud
[BLE] advertising as "ESP32-RTK-4AAE" (xx:xx:xx:xx:4a:ae)
[SYS] watchdog 5000 ms
[SYS] ESP32-RTK-4AAE via BLE - UART1 @ 230400 (RX=GPIO17, TX=GPIO16) - init NO REPLY (receiver not answering)
[STAT] BLE waiting  up 0 B/s (0)  down 0 B/s (0)  GNSS NO REPLY
```

### Watchdog reset (previous run hung)

If the board reboots on its own after sitting in the field, it likely hit the task
watchdog — a 5-second timer that forces a restart when `loop()` stops returning.

```
[SYS] previous run ended by watchdog reset (loop() hung)
[GNSS] rover init: protocol=auto, target baud=115200, port=default
[GNSS] detected ComNav at 115200 baud
[GNSS] ComNav rover init on COM3
…
[GNSS] init done - COM3 is in RTCM auto-detect mode at 115200 baud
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
[GNSS] receiver answered at 230400 baud
[UBX] receiver firmware: …
[GNSS] config path: classic CFG-* (fw …, PROTVER 27.50)
[GNSS] UART1 at 230400 baud: UBX+RTCM3 in, UBX+NMEA out
[UBX] CFG-RATE                 ACK
[UBX] CFG-NAV5                 ACK
[UBX] CFG-TMODE3               NAK
[UBX] VALSET TMODE=0           ACK
[UBX] VALSET ANT-VOLTCTRL      ACK
[UBX] VALSET save              ACK
[GNSS] init done - u-blox is a 1 Hz RTK rover at 230400 baud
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

## Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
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

## 3. On-board NTRIP client (after flashing)

The rover can fetch RTCM3 corrections from an NTRIP caster over Wi-Fi — no phone needed for the
correction path. This is configured **after flashing**, through the dashboard.

1. Power the rover and connect to its Wi-Fi AP (`ESP32-RTK`, password `12345678`).
2. Open `http://192.168.4.1/` — the dashboard.
3. In the **NTRIP** card fill in:
   - **Wi-Fi SSID / Password** — the network with internet access (phone hotspot, router, 4G modem).
   - **Host / Port / Mountpoint** — your caster (e.g. `pidt.net`, `2101`, `2307`).
   - **Username / Password** — caster credentials if required.
   - **GGA interval** — seconds between position uploads to the caster. `0` disables it.
     VRS mountpoints need GGA; plain RTCM casters usually do not.
4. Press **Save**. The rover joins the new Wi-Fi and the NTRIP client connects to the caster.

Settings are stored in flash (NVS) and survive reboots. The client reconnects automatically if
the caster drops the connection.

> ⚠️ **The NTRIP tab only appears when the dashboard is served by the rover itself**
> (`http://192.168.4.1/`). Opening the HTML file from disk leaves the tab with a note saying so.

---

Next: back to the **[README](README.md)** for pairing and app setup, or
**[COMMANDS.md](COMMANDS.md)** to change what the receiver outputs.