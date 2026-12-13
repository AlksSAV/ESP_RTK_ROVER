# FLASHING.md — Getting the Firmware onto the XIAO ESP32C6

Two routes, easiest first:

| Route | Needs | For |
|---|---|---|
| **[PlatformIO](#1-platformio-from-source)** | VS Code + PlatformIO | Anyone changing `config.h` or the K803 commands |
| **[esptool](#2-esptool-manual)** | Python + esptool | CI, scripted installs, awkward setups |

- [PlatformIO (from source)](#1-platformio-from-source)
- [esptool (manual)](#2-esptool-manual)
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
| `xiao_esp32c6_ble` | ComNav K803 | **Default.** BLE + Wi-Fi AP, K803 configured over ASCII at boot |
| `xiao_esp32c6_f9p` | u-blox ZED-F9P / ZED-X20P | Same bridge, UBX receiver init instead of the ComNav command set. The configuration path (classic CFG-* vs CFG-VALSET) is picked at boot |
| `xiao_esp32c6_um980` | Unicore UM980 | Same bridge, Unicore ASCII receiver init: baud probed with `VERSION`, port moved to `GNSS_BAUD`, logs cleared, rover mode re-asserted, NMEA at 1 Hz |
| `xiao_esp32c6_um982` | Unicore UM982 | Same sequence plus `MODE HEADING2`: dual-antenna heading, `$GNTHS` and `$GNHPR` added to the 1 Hz NMEA |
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

For a **Unicore UM982 with two antennas**, build the UM982 environment. It runs the same Unicore
sequence and then switches the receiver into dual-antenna heading mode, adding `$GNTHS` (true
heading) and `$GNHPR` (heading, pitch, roll) to the NMEA stream:

```powershell
pio run -e xiao_esp32c6_um982 -t upload
```

Set `GNSS_UM982_BASELINE_CM` in `src/config.h` to the measured distance between the two antenna
phase centres before flashing if you know it; at the default `0` the receiver measures the
baseline itself.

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
| `GNSS_INIT_UM982` | `1` for a Unicore UM982 with two antennas (set by the `xiao_esp32c6_um982` env) |
| `GNSS_UM982_BASELINE_CM` | Distance between the two UM982 antenna phase centres, in cm. `0` (default) lets the receiver measure it |
| `GNSS_UM980_PORT` | Which UM980/UM982 port the ESP32 is wired to — `COM1` by default, `COM3` is the module's own USB connector. Every log command names it |
| `GNSS_UBX_DYNMODEL` | F9P dynamic model: 3 pedestrian (default), 0 portable, 2 stationary |
| `USE_PPS` | `1` only together with a wire on `PIN_PPS`; a floating pin counts noise and the stats line then reports a fake pulse rate |
| `USE_WIFI_AP` | `0` for BLE only |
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

If the board does not enumerate, put it into download mode by hand: hold **BOOT (B)**, tap
**RESET (R)**, release **BOOT**. Some XIAO clones need this every time.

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

Next: back to the **[README](README.md)** for pairing and app setup, or
**[COMMANDS.md](COMMANDS.md)** to change what the receiver outputs.