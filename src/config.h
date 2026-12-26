#pragma once

// ---------------------------------------------------------------------------
// Wiring / UART  -  Seeed XIAO ESP32-C6
// ---------------------------------------------------------------------------
// Defaults below match the XIAO pads; platformio.ini repeats them as -D flags,
// so changing them here and there is redundant but harmless.
//
//   GNSS TX (blue)  ->  D7 / GPIO17  ->  ESP32-C6 RX
//   GNSS RX (green) ->  D6 / GPIO16  ->  ESP32-C6 TX
//
// The C6 has no Bluetooth Classic radio, so the phone link is BLE only.

#ifndef GNSS_UART_NUM
#define GNSS_UART_NUM 1
#endif
#ifndef PIN_GNSS_RX
#define PIN_GNSS_RX 17  // ESP32 in  <- GNSS TX  (NMEA)
#endif
#ifndef PIN_GNSS_TX
#define PIN_GNSS_TX 16  // ESP32 out -> GNSS RX  (RTCM corrections)
#endif

// Default UART baud, used until the dashboard stores another one in NVS.
// The boot probe scans the standard rates, so the receiver does not have to
// start at this speed.
//
// 230400 is the working rate every supported receiver documents: ComNav V3.1
// command COM, Unicore N4 manual V2 EN R1.16 Table 4-3 and u-blox all list it,
// and it carries the NMEA and RTCM traffic with room to spare. The higher
// rates are left to the dashboard: 460800 / 921600 are documented for ComNav
// and Unicore, while u-blox takes any 32-bit value and its manual names no
// maximum, so a default above 230400 would be a guess for one of the three.
#define GNSS_BAUD 230400

// Tie GNSS GND to the board GND. The receiver draws 150-300 mA during
// acquisition; feed it from VBUS, not from a 3V3 regulator.

// ---------------------------------------------------------------------------
// Receiver init - universal build
// ---------------------------------------------------------------------------
// One image configures any of the supported receivers. At boot the dispatcher
// probes the UART at the standard rates and picks the protocol that answers:
// ComNav K803 ASCII, u-blox UBX (F9P / X20P) or Unicore ASCII (UM980 / UM982).
// The protocol, target baud, receiver port and UM982 baseline are stored in
// NVS and edited from the dashboard; the defines below are only the defaults
// used on a fresh board or with an erased NVS.
//
// Each flag can still be set to 0 to drop a protocol from a custom build.

// ComNav K803 as an RTK rover (ASCII).
// Safe to repeat every boot: it first pulls the port back out of RTCM
// auto-detect, where the receiver ignores ASCII commands.
#ifndef GNSS_INIT_K803
#define GNSS_INIT_K803 1
#endif

// u-blox ZED-F9P / ZED-X20P as an RTK rover (UBX).
// One image drives both generations, chosen at run time by probing for
// CFG-MSG rather than by a build flag:
//   * HPG 1.51 (PROTVER 27.50, F9P) - classic CFG-PRT/RATE/NAV5/MSG/TP5/
//     TMODE3. Marked deprecated but still accepted, and unlike CFG-VALSET one
//     unsupported key cannot take a whole batch down.
//   * HPG 2.10 (PROTVER 50.11, X20P) - the classic messages no longer exist,
//     so every setting goes through the CFG-VALSET key database instead.
#ifndef GNSS_INIT_UBX
#define GNSS_INIT_UBX 1
#endif

// Unicore UM980 / UM982 as an RTK rover (ASCII).
// Speaks the Unicore ASCII command set: finds the receiver's baud by asking
// for VERSION, moves the port to the configured baud, clears its logs, puts
// it back into rover mode, then streams NMEA at 1 Hz. RTCM3 corrections need
// no setup - the receiver identifies the RTCM format on its own.
// The model in the VERSION banner decides UM980 (rover) vs UM982 (dual-antenna
// heading mode); no separate build is needed.
#ifndef GNSS_INIT_UM980
#define GNSS_INIT_UM980 1
#endif

// Receiver port used for ComNav ASCII commands (UNLOGALL / LOG / INTERFACEMODE)
// when the NVS port setting is empty. A ComNav has COM1..COM5; COM3 is this
// board's wiring. Wrong value = commands accepted but applied to another port.
#ifndef GNSS_CMD_PORT
#define GNSS_CMD_PORT "COM3"
#endif

// Receiver port used for Unicore ASCII commands when the NVS port setting is
// empty. A UM980 has COM1, COM2 and COM3, where COM3 is the module's own USB
// connector.
#ifndef GNSS_UM980_PORT
#define GNSS_UM980_PORT "COM1"
#endif

// Default UM982 baseline length between the two antennas, in centimetres, and
// the tolerable error on it (manual 4.17 CONFIG HEADING LENGTH). Used until
// the dashboard stores another value in NVS.
//
// 0 = do not send the command and let the receiver measure the baseline itself.
// That is the honest default: a wrong length is worse than none, because the
// engine then trusts a number that is not true. Set it to the measured
// distance between the two antenna phase centres once you know it.
#ifndef GNSS_UM982_BASELINE_CM
#define GNSS_UM982_BASELINE_CM 0
#endif

// Default pole (rod) length for UM982 tilt compensation, in centimetres: the
// distance from the ANT1 phase centre down the pole to the point where the
// pole touches the ground. Used until the dashboard stores another value in
// NVS. The receiver itself is not configured with it - the dashboard uses it
// to recompute the antenna position onto the ground point from $GNHPR.
//
// 0 = tilt compensation off; the dashboard shows the antenna position only.
// Applies to a UM982 whose two antennas are mounted along the pole with ANT1
// (master, the one GGA refers to) at the top - see HARDWARE.md.
#ifndef GNSS_POLE_LEN_CM
#define GNSS_POLE_LEN_CM 0
#endif

// UBX-CFG-NAV5 dynamic model: 0 portable, 2 stationary, 3 pedestrian,
// 4 automotive, 5 sea, 6 airborne <1g. Pedestrian is the honest default for a
// pole that is carried between points; stationary filters harder but lets the
// solution lag while the pole moves.
#ifndef GNSS_UBX_DYNMODEL
#define GNSS_UBX_DYNMODEL 3
#endif

// Navigation and NMEA rate in hertz, the default the receiver is configured
// with. Every supported receiver can go higher - u-blox through CFG-RATE,
// ComNav through SET PVTFREQ / SET RTKFREQ plus the per-log ONTIME period,
// Unicore through the rate argument of each NMEA log - so the value is stored
// in NVS and edited from the dashboard; this is only what a fresh unit gets.
//
// 1 Hz is the honest default: it is what a pole standing on a point needs, it
// keeps the UART at a few kilobits, and it is what every supported receiver
// does out of the box. Raising it is a deliberate act in the dashboard, not
// something a boot should change on its own.
#ifndef GNSS_RATE_HZ
#define GNSS_RATE_HZ 1
#endif

// Per-message settle time during UBX init. The receiver answers ACK/NAK in
// milliseconds; the window is generous because a flash write (CFG-CFG) is slow.
#ifndef GNSS_UBX_WAIT_MS
#define GNSS_UBX_WAIT_MS 400
#endif

// Baud probe window per rate during UBX autodetect.
#ifndef GNSS_UBX_PROBE_MS
#define GNSS_UBX_PROBE_MS 600
#endif

// Window per protocol per baud while the boot dispatcher identifies a
// receiver. The answer comes in milliseconds; the window only has to outlast
// a receiver that is still booting or busy with a flash write.
#ifndef GNSS_DETECT_PROBE_MS
#define GNSS_DETECT_PROBE_MS 300
#endif

// Per-command settle time. The whole sequence costs roughly
// 2 s + (commands x this), so ~13 s of boot before the bridge comes up.
#define GNSS_CMD_WAIT_MS 600

// Commands that stay silent after all their retries are counted; once that
// count reaches this threshold the receiver is treated as dead (NO_REPLY)
// rather than merely unhappy (WARN). Below the threshold a silenced command
// is logged but the bridge still starts normally.
#ifndef GNSS_INIT_NO_REPLY_THRESHOLD
#define GNSS_INIT_NO_REPLY_THRESHOLD 3
#endif

// ---------------------------------------------------------------------------
// Phone link name (BLE advertisement)
// ---------------------------------------------------------------------------
// BLE appends "-XXXX", the last two octets of the radio's own address, so two
// rovers in the same field are tellable apart in a scan list and a phone's bond
// for one is never reused for the other.
#define LINK_DEVICE_NAME "ESP32-RTK"

// ---------------------------------------------------------------------------
// BLE
// ---------------------------------------------------------------------------
#define BLE_TX_POWER_DBM 9  // -12..+20; higher = more range, more current
#define BLE_ENABLE_BONDING 1

// Nordic UART Service - what SW Maps, Lefebure, GNSS Master expect over BLE.
#define NUS_SERVICE_UUID "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define NUS_RX_CHAR_UUID "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  // phone writes
#define NUS_TX_CHAR_UUID "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  // phone subscribes

#define BLE_NOTIFY_MAX 244  // payload at MTU 247; clamped to real MTU at runtime
#define BLE_DOWNLINK_BUF 4096

// ---------------------------------------------------------------------------
// Buffering
// ---------------------------------------------------------------------------
#define UART_RX_BUF 4096  // GNSS -> us; must absorb a radio stall
#define UART_TX_BUF 2048  // us -> GNSS
#define BRIDGE_CHUNK 512  // max bytes moved per pump in either direction

// Flush a partial packet after this long with no new GNSS bytes, so the tail of
// an NMEA burst is not held back waiting for a full chunk.
#define UPLINK_FLUSH_MS 12

// ---------------------------------------------------------------------------
// 1 PPS (optional)
// ---------------------------------------------------------------------------
// Enable to capture the 1 PPS time-pulse from the GNSS receiver on a GPIO pin.
// The receiver must be configured to output PPS (PPSCONTROL ENABLE ...).
// Frequency (Hz) is reported in the periodic stats line on the USB console.
// Not needed for basic GIS work; useful for debugging and time-sync projects.
//
// Off by default: with no pulse wired to PIN_PPS the floating input reads as a
// few hundred Hz of noise, which makes the stats line lie about a time
// reference the rover does not have. Turn this on together with the wire.
#ifndef USE_PPS
#define USE_PPS 0
#endif
#ifndef PIN_PPS
#define PIN_PPS 2  // GPIO2 / D2 / A2 - interrupt-capable pin on XIAO ESP32-C6
#endif

// ---------------------------------------------------------------------------
// Battery voltage sense (optional)
// ---------------------------------------------------------------------------
// The rover runs from a 1S LiPo through a charge+boost module. The pack
// voltage is read through a 1:2 divider into the C6's ADC:
//
//   BAT+ --[R1]--+--[R2]-- GND
//                |
//                +-- pin A1 / D1 / GPIO1, with C1 100 nF to GND
//
// The C6 ADC is calibrated from eFuse (curve fitting), so
// analogReadMilliVolts() gives a usable absolute value and the divider ratio
// is the only correction that matters. 1 % resistors are far inside the ~10 %
// accuracy the charge estimate claims.
//
// Turn this off (0) when no divider is wired: a floating ADC pin reads noise,
// and the dashboard would then report a charge the rover does not have.
#ifndef USE_BATTERY
#define USE_BATTERY 1
#endif
#ifndef PIN_BATTERY
#define PIN_BATTERY 1  // XIAO A1 / D1 / GPIO1 - ADC1 channel 1
#endif

// Divider ratio BAT+ -> R1 -> pin -> R2 -> GND. 1:2 (100k + 100k) keeps the
// pin at half the pack voltage - inside the 12 dB attenuation range - and
// draws only ~21 uA, invisible against the receiver's own draw.
#ifndef BATTERY_DIVIDER
#define BATTERY_DIVIDER 2.0f
#endif

// How often a fresh average is taken, and how many samples go into it. The
// pack sags 0.1-0.2 V under the receiver's current spikes, so the reading is
// averaged and then smoothed; a slow update is fine for a charge estimate.
#ifndef BATTERY_SAMPLE_MS
#define BATTERY_SAMPLE_MS 2000
#endif
#ifndef BATTERY_AVG_SAMPLES
#define BATTERY_AVG_SAMPLES 16
#endif

// Exponential smoothing over the averaged samples (0..1). Blunts the sag from
// BLE/Wi-Fi bursts without lagging the real trend.
#ifndef BATTERY_EMA_ALPHA
#define BATTERY_EMA_ALPHA 0.25f
#endif

// Levels: below LOW the charge estimate is yellow, below CRITICAL red. The
// rover keeps working either way - these only colour the dashboard.
#ifndef BATTERY_LOW_V
#define BATTERY_LOW_V 3.5f
#endif
#ifndef BATTERY_CRITICAL_V
#define BATTERY_CRITICAL_V 3.3f
#endif

// ---------------------------------------------------------------------------
// Task watchdog
// ---------------------------------------------------------------------------
// The core leaves loopTask unsubscribed from the task watchdog, so a loop()
// that stops returning - stuck in a BLE call, spinning on a dead UART - leaves
// the rover streaming nothing and giving no sign of life. With the watchdog on,
// that becomes a reboot and a working bridge within a few seconds, which is the
// right outcome for a unit left on a pole.
//
// Only loopTask is subscribed. The idle task is deliberately NOT: while NMEA is
// streaming, loop() returns without yielding on almost every pass, so idle
// would look starved during completely normal operation.
//
// Subscribed at the end of setup(), not the start: receiver init blocks for
// ~13 s in setup() and would trip the watchdog mid-init.
#ifndef USE_TASK_WDT
#define USE_TASK_WDT 1
#endif
#ifndef TASK_WDT_TIMEOUT_MS
#define TASK_WDT_TIMEOUT_MS 5000
#endif

// ---------------------------------------------------------------------------
// Wi-Fi AP + WebSocket (optional)
// ---------------------------------------------------------------------------
// Enable to broadcast NMEA over a Wi-Fi access point in addition to BLE.
// The ESP32-C6 can run BLE and Wi-Fi simultaneously — they share the RF
// front-end but use different time slots, so the UART pipe is not affected.
//
// When enabled, a WebSocket server listens on WEBSOCKET_PORT and mirrors
// every NMEA byte that arrives on the uplink. rtk-monitor.html detects
// the transport and switches between BLE (Web Bluetooth) and WebSocket.
//
// iOS Safari supports WebSockets but drops them when the page goes to the
// background — the browser kills all background tasks. Android Chrome works
// better because it keeps WebSocket open more reliably.
#ifndef USE_WIFI_AP
#define USE_WIFI_AP 1
#endif
#ifndef WIFI_AP_SSID
#define WIFI_AP_SSID "ESP32-RTK"
#endif
#ifndef WIFI_AP_PASS
#define WIFI_AP_PASS "12345678"
#endif
#ifndef WEBSOCKET_PORT
#define WEBSOCKET_PORT 81
#endif

// ---------------------------------------------------------------------------
// NTRIP client (optional)
// ---------------------------------------------------------------------------
// Enable to fetch RTCM3 corrections from an NTRIP caster over Wi-Fi STA.
// The rover no longer depends on the phone for corrections - it connects to
// the caster itself and feeds the receiver directly.
//
// Requires Wi-Fi STA to be configured and connected to a network with internet
// access (phone hotspot, router, 4G modem). Settings are stored in NVS and
// edited from the dashboard.
#ifndef USE_NTRIP
#define USE_NTRIP 1
#endif

// ---------------------------------------------------------------------------
// NMEA simulator (bench testing only)
// ---------------------------------------------------------------------------
// Replace the receiver with an internal generator: 1 Hz GGA/GSA/GST/RMC around
// a fixed position with GGA quality 4 (RTK fixed). Lets the whole phone link -
// BLE advertisement, GATT, notify, NMEA parsing in the GIS app, the status LED -
// be verified with nothing wired to D6/D7. The GNSS UART and the receiver init
// sequence are skipped entirely.
//
// Set from platformio.ini (env xiao_esp32c6_sim). NEVER ship this build: it
// reports a position the hardware never measured.
#ifndef USE_NMEA_SIM
#define USE_NMEA_SIM 0
#endif

// ---------------------------------------------------------------------------
// Debug / LED
// ---------------------------------------------------------------------------
#define DEBUG_USB 1  // stats + link state on the USB console (UART0)
#define DEBUG_STATS_MS 5000

// The LED reports the receiver's own solution, read passively from GGA. This
// LED is single-colour, so it carries only the rhythm: steady on for rtk fixed,
// single and no reply; blinking for float, an init fault and no fix. The colour
// split is on the RGB LED below - see main.cpp for the full map.
#define USE_STATUS_LED 1
#ifndef LED_ACTIVE_LOW
#define LED_ACTIVE_LOW 1  // XIAO ESP32-C6 built-in LED is active-low
#endif

// ---------------------------------------------------------------------------
// Status LED - RGB (optional)
// ---------------------------------------------------------------------------
// A three-colour LED with a common anode, the same part esp32-xbee drives:
// the common pin goes to 3V3 and a channel lights up when its GPIO is pulled
// low. Each channel is PWM (LEDC, 8-bit), so the pattern carries colour as well
// as rhythm - on a pole that is readable from further away than the single
// on-board LED, and "green steady" needs no counting of flashes.
//
// The default pins are the ones esp32-xbee uses and all three are free on the
// XIAO ESP32-C6: D3/D4/D5 = GPIO21/22/23. Move them here if your board is wired
// differently - the build flags in platformio.ini do not repeat them.
//
// With the receiver init and the GNSS UART on GPIO16/17 and PPS on GPIO2, these
// are the only three adjacent free pins. D4/D5 double as I2C SDA/SCL, which this
// firmware does not use.
#ifndef USE_RGB_STATUS_LED
#define USE_RGB_STATUS_LED 1
#endif
#ifndef PIN_LED_R
#define PIN_LED_R 21  // XIAO D3
#endif
#ifndef PIN_LED_G
#define PIN_LED_G 22  // XIAO D4
#endif
#ifndef PIN_LED_B
#define PIN_LED_B 23  // XIAO D5
#endif
#ifndef LED_RGB_ACTIVE_LOW
#define LED_RGB_ACTIVE_LOW 1  // common anode: low = lit
#endif
#ifndef LED_RGB_PWM_HZ
#define LED_RGB_PWM_HZ 1000
#endif
// 0..255. Full duty on all three channels is uncomfortably bright on a dark
// pole, so the default runs at roughly a third.
#ifndef LED_RGB_BRIGHTNESS
#define LED_RGB_BRIGHTNESS 96
#endif
// Blink period in ms, half on and half off. The LED is read from across a
// field, where a fast flicker averages out to a dim glow; 500 ms survives that.
#ifndef LED_BLINK_PERIOD_MS
#define LED_BLINK_PERIOD_MS 500
#endif

// How long a GGA stays believable. The receiver is configured for 1 Hz, so
// four missed epochs mean the stream stopped, not that the fix is stale.
#ifndef GNSS_FIX_TIMEOUT_MS
#define GNSS_FIX_TIMEOUT_MS 4000
#endif
