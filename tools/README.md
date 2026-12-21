# tools

Scripts for talking to the GNSS receiver from a PC, without a phone in the way. Three groups:
the **K803 over USB-TTL**, the **u-blox F9P over USB-TTL** (UBX instead of ASCII), and scripts
that go **through the rover's own WebSocket bridge** with the ESP32 in circuit.

A receiver fault and a firmware fault look identical from the phone — no NMEA, no fix. A
**3.3 V USB-TTL adapter** removes the firmware from the picture: the receiver speaks plain
ASCII over UART, so a PC can configure it, interrogate it and measure it. Wiring is in
[HARDWARE.md → Testing the receiver without the ESP32](../HARDWARE.md#testing-the-receiver-without-the-esp32).

## Requirements

```
pip install pyserial
```

`embed_html.py` additionally needs the PlatformIO environment the rest of the project uses.

## Receiver scripts

All take the Windows port as the first argument and talk 115200 8N1 with CR+LF terminators.
Each one leaves the receiver in `COMPASSNAV` mode, and none of them calls `SAVECONFIG` — a
power cycle always restores the previous state.

| Script | What it does |
|---|---|
| `probe_k803.py` | Listens passively, then sends `LOG VERSION`. Extra arguments are sent as commands |
| `replay_boot.py` | Sends exactly the firmware's `kCommands[]`, in order, and prints a per-command verdict |
| `probe_interfacemode.py` | Applies a candidate `INTERFACEMODE` to a port and reads its `RxType`/`TxType` back through `LOG COMCONFIG` — this is how "which mode still emits NMEA" was settled |
| `test_saveconfig.py` | Checks whether `SAVECONFIG` is heard after `INTERFACEMODE … AUTO AUTO ON` |
| `test_autoparse.py` | Separates "the port stopped parsing ASCII" from "this command is unsupported" |
| `test_ae.py` | Steps `SET AE` through `100M` / `OFF` / `25M` and counts satellites at each |
| `test_ecutoff.py` | Drops the elevation mask to 0° and samples `GPGSV` for several minutes |
| `scan_spectrum.py` | Sweeps L1 and L5 through `SCANSPECTRUM` + the binary `SPECTRUMB` log |
| `ntrip_to_receiver.py` | Streams RTCM3 from an NTRIP caster into the receiver and watches `GGA` |
| `check_links.py` | Verifies relative links and anchors across the Markdown files |

### Feeding corrections straight into the receiver

The one test that exercises the whole correction path without the ESP32 or a phone:

```powershell
python tools/ntrip_to_receiver.py COM17 2307
```

It reads `host` / `port` / `login` / `pass` from **`.ntrip`** in the project root (one
`key value` pair per line, git-ignored, never printed), switches COM1 to `AUTO`, and pushes
caster bytes into the UART. Then it reports the `GGA` fix quality it observed.

Expected progression on a good sky: `1` (SINGLE) → `5` (RTK FLOAT) → `4` (RTK FIXED). Reaching
`5` proves the corrections are arriving; only a clean environment gets you `4`.

Pick the mount point nearest the rover — a long baseline costs accuracy and time to fix. Base
line and the RTCM message types each mount point serves are visible in the caster's own
statistics page.

### Typical sequence

Start here on any new board:

```powershell
python tools/probe_k803.py COM13
```

If `LOG VERSION` answers, the link works. Then check that the firmware's own configuration
sequence actually lands:

```powershell
python tools/replay_boot.py COM13 [COM3] [RATE]
```

The second argument is the receiver port the ESP32 is wired to, the third the NMEA rate in hertz
(`1`, `2`, `5` or `10`, default `1`) — it sets `SET PVTFREQ` / `SET RTKFREQ` and the `ONTIME`
period of GGA, GSA, RMC and VTG, so a rate the build refuses shows up here as `REJECTED` before
anything is flashed.

`VERDICT: OK` means every command was accepted. `WARN` means some command came back
`Error! Invalid key word!` — the link is fine, that command is not supported by this build.
`NO REPLY` means the receiver stopped answering partway through and everything after that
point is unconfigured.

### When there are no satellites

Start outdoors. `$GPGSV,1,1,00` with zero satellites in view is most often a missing sky, not a
missing antenna — glass (especially low-E coated), a balcony slab and a wall can hide everything.

```powershell
python tools/probe_k803.py COM13 "LOG COM1 GPGSV ONTIME 1"   # outside, antenna flat and up
```

If satellites still do not appear, work through the checklist in
[HARDWARE.md → When no satellites appear at all](../HARDWARE.md#when-no-satellites-appear-at-all):
the elevation mask, the DC bias **under load**, the connector, then a substitute antenna.

```powershell
python tools/test_ecutoff.py COM13 300    # a 10 degree mask plus a wall hides the sky
python tools/test_ae.py COM13             # antenna-electronics clock: no effect on a BT-800D
```

### What the spectrum sweep can and cannot show

```powershell
python tools/scan_spectrum.py COM13
```

`SCANSPECTRUM` sweeps the receiver's front end. It is useful for **interference** — a narrow peak
above a flat floor is a real emitter. It is **not** a satellite detector: GNSS signals sit about
20 dB below the noise floor in the swept band, so a working antenna and a dead one both look
flat. Do not conclude "no signal" from a flat profile.

Two traps: levels are in arbitrary units (no dBm calibration in V3.1), and a sweep can return
fewer points than requested — check the point count before comparing two profiles.

The decisive antenna test is a multimeter, not a script: measure DC on the centre pin with the
antenna **disconnected** and then **connected**. A sag under load means the LNA is drawing
current; an unchanged reading means it is not.

## u-blox F9P (USB-TTL, UBX)

Same idea, a different protocol: these speak UBX to a ZED-F9P on a PC port, so the receiver can
be verified before it is wired to the ESP32. Target firmware HPG 1.51 (PROTVER 27.50).

| Script | What it does |
|---|---|
| `ubx_probe.py` | finds the baud (115200 / 38400 / 9600), then reports identity, ports and satellites |
| `ubx_diag.py` | antenna status through `MON-RF`, plus `NAV-SAT` |
| `ubx_gnss.py` | enabled signal masks through `CFG-GNSS` — `CFG-VALGET` NAKs on HPG 1.51, so this is the only readable view |
| `ubx_init_check.py` | replays the firmware's F9P boot sequence, message for message, and prints ACK / NAK / silence for each |
| `ubx_nmea_rate.py` | applies the firmware's NMEA split at 2/5/10 Hz and measures the interval and frequency of each sentence type on UART1 |
| `ubx_nmea.py` | prints NMEA on the USB port; the firmware enables NMEA on UART1 only, so this turns it on in the RAM layer (lost on a power cycle, flash untouched) |

```powershell
python tools/ubx_probe.py COM25          # who is on this port, at what baud
python tools/ubx_init_check.py COM25     # does the firmware's own sequence land?
python tools/ubx_init_check.py COM25 10  # ... at 10 Hz instead of 1 Hz
python tools/ubx_nmea_rate.py COM25      # measure intervals at 2, 5 and 10 Hz
python tools/ubx_diag.py COM25           # is the antenna powered and heard?
```

`ubx_init_check.py` takes the NMEA rate as a second argument (`1`, `2`, `5` or `10`, default `1`):
it sets `CFG-RATE` and the `CFG-MSG` rate of GGA, GSA, RMC and VTG, leaving GST and ZDA at 1 Hz
and asking GSV once every 5 seconds (`5 × RATE` epochs) — the same split the firmware uses.

`ubx_nmea_rate.py` takes the port and, optionally, the rates to test (default `2 5 10`). It
configures the receiver the same way — classic `CFG-*` on the F9P, `CFG-VALSET` on the X20P —
timestamps every sentence on UART1 for 12 s per rate and prints the expected versus measured
frequency (GGA/GSA/RMC/VTG = RATE, GST/ZDA = 1 Hz, GSV = 0.2 Hz per constellation). Configuration
is RAM only: a power cycle restores the previous state.

`ubx_init_check.py` is what found the two faults a healthy receiver hides: RTCM3 is protocol bit
`0x20`, not `0x0004` (that one is RTCM2), and a `CFG-PRT` was skipped whenever the baud already
matched — so a chip sitting at 115200 kept whatever masks u-center had left in it and streamed
nothing while answering every ping.

## Through the rover's own bridge

The bridge is byte-transparent, so a PC on the rover's Wi-Fi AP can push bytes straight to the
GNSS UART — the same port the phone's corrections arrive on. This is the only bench setup where
the correction path being tested is the one the phone uses.

| Script | What it does |
|---|---|
| `ws_ubx.py` | sends UBX frames through the bridge (`monver`, `reset`) and prints what comes back |
| `ws_rtcm_check.py` | switches on `UBX-RXM-RTCM` and tallies the receiver's verdict per correction — used by the engine, ignored, or CRC failure — grouped by RTCM message id |

```powershell
python tools/ws_rtcm_check.py 192.168.4.1 60
```

`ws_rtcm_check.py` separates three failures that look identical on the dashboard: no corrections
arriving, corrections arriving but the engine ignoring them, and corrections understood — in
which case the problem is geometry, not the link. It enables `UBX-RXM-RTCM` in the RAM layer only
and switches it off again at the end. It has **not** been run end to end yet: it was written for
a balcony test where the PC turned out to sit on a different network from the rover's AP, so the
PC has to be joined to that AP first.

## Notes

- **Port name versus port number.** The scripts take a Windows port (`COM13`).
  The receiver port (the **Receiver** card setting in the dashboard, `GNSS_CMD_PORT` in
  `src/config.h` as its default) is the receiver's own label — `COM3` on this board, the port
  the ESP32 is wired to — and has nothing to do with it.
- **`OK!` is not proof.** `LOG TRACKSTATA` answers `OK! Command accepted!` and emits nothing.
  These scripts report what actually came back, not just the acknowledgement.
- **Binary logs need the `B` suffix.** `LOG SPECTRUM` is accepted and silent; `SPECTRUMB`
  produces data. `scan_spectrum.py` handles the ComNav binary header
  (`AA 44 12`, length, message ID, body length, 32-bit CRC).
- **A repeating `CBOOT` banner is a cable fault.** If `probe_k803.py` prints
  `CBOOT … / Loading...` over and over, the receiver is rebooting, not ignoring you. See
  [COMMANDS.md → Recovery](../COMMANDS.md#recovery-when-the-port-stops-answering).

## Firmware helper

| Script | What it does |
|---|---|
| `embed_html.py` | Inlines `web/rtk-monitor.html` into `src/web_dashboard.h` as a `PROGMEM` string for the Wi-Fi AP build. Runs automatically as a PlatformIO extra script before every build — no need to invoke it by hand |
| `test_dashboard.mjs` | Runs the dashboard's `<script>` in node against a DOM stub and asserts what it renders for known sentences — no browser and no receiver needed |

### Testing the dashboard without a receiver

`web/rtk-monitor.html` has no build step, so nothing catches a parser regression — a field read
from the wrong column, a card filled on only one of two code paths, markup left visible on
screen. `test_dashboard.mjs` extracts the page's own `<script>`, runs it in node with a stub DOM,
feeds it real `BESTPOSA` / `BESTNAVA` / `GGA` / `GST` sentences and binary `UBX-NAV-PVT` frames
through `feedBytes()` — the same byte-oriented splitter both transports use — and asserts on the
rendered text.

```powershell
node tools/test_dashboard.mjs
```

It covers: `#BESTPOSA` and `#BESTNAVA` surviving the line filter, height arithmetic (MSL + geoid
separation = ellipsoidal), correction age and satellites used, dashes instead of zeros when
`Pos type` is `NONE`, the GGA fallback when the native log is off, `UBX-NAV-PVT` (fix type,
`carrSoln`, `gnssFixOK`, σ, position) and its Fletcher checksum, a frame split across chunks
mixed with ASCII lines, the 5 s staleness cutoff, and that every element the render path writes
to exists in the markup. Requires node; exits non-zero on failure.
