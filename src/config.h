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

#define GNSS_BAUD 115200

// Tie GNSS GND to the board GND. The receiver draws 150-300 mA during
// acquisition; feed it from VBUS, not from a 3V3 regulator.

// ---------------------------------------------------------------------------
// Receiver init - ComNav K803 as an RTK rover
// ---------------------------------------------------------------------------
// Runs once in setup(), before the bridge starts, and replaces the PC-side
// Python setup script. Safe to repeat every boot: it first pulls the port back
// out of RTCM auto-detect, where the receiver ignores ASCII commands.
//
// Set to 0 for a receiver that is already configured, or one that does not
// speak the ComNav/NovAtel command set (u-blox, Septentrio, ...).
#ifndef GNSS_INIT_K803
#define GNSS_INIT_K803 1
#endif

// ---------------------------------------------------------------------------
// Receiver init - u-blox ZED-F9P / ZED-X20P as an RTK rover (UBX)
// ---------------------------------------------------------------------------
// Alternative to GNSS_INIT_K803, selected per build environment (see
// platformio.ini -> env:xiao_esp32c6_f9p). Speaks the UBX binary protocol
// instead of the ComNav ASCII set: probes UART1 at GNSS_BAUD / 38400 / 9600,
// moves the receiver to GNSS_BAUD, then configures a 1 Hz rover that streams
// NMEA and accepts RTCM3 corrections on the same UART the bridge uses.
//
// One image drives both generations, chosen at run time by probing for
// CFG-MSG rather than by a build flag:
//   * HPG 1.51 (PROTVER 27.50, F9P) - classic CFG-PRT/RATE/NAV5/MSG/TP5/
//     TMODE3. Marked deprecated but still accepted, and unlike CFG-VALSET one
//     unsupported key cannot take a whole batch down.
//   * HPG 2.10 (PROTVER 50.11, X20P) - the classic messages no longer exist,
//     so every setting goes through the CFG-VALSET key database instead.
#ifndef GNSS_INIT_UBX
#define GNSS_INIT_UBX 0
#endif

// ---------------------------------------------------------------------------
// Receiver init - Unicore UM980 as an RTK rover (ASCII)
// ---------------------------------------------------------------------------
// Alternative to both of the above, selected per build environment (see
// platformio.ini -> env:xiao_esp32c6_um980). Speaks the Unicore ASCII command
// set: finds the receiver's baud by asking for VERSION, moves the port to
// GNSS_BAUD, clears its logs, puts it back into rover mode, then streams NMEA
// at 1 Hz. RTCM3 corrections need no setup - the receiver identifies the RTCM
// format on its own.
#ifndef GNSS_INIT_UM980
#define GNSS_INIT_UM980 0
#endif

// The receiver port the ESP32 UART is wired to. A UM980 has COM1, COM2 and
// COM3, where COM3 is the module's own USB connector; every log command names
// the port, so a wrong value here means commands that are accepted but
// configure a port nothing listens to. Check it against the board you have and
// in the boot log.
//
// A UM982 uses the same Unicore ASCII set, so the same define names its port.
#ifndef GNSS_UM980_PORT
#define GNSS_UM980_PORT "COM1"
#endif

// ---------------------------------------------------------------------------
// Receiver init - Unicore UM982 as a dual-antenna RTK rover (ASCII)
// ---------------------------------------------------------------------------
// Same command set as the UM980, plus the two-antenna heading engine:
// MODE HEADING2 switches the receiver to heading mode, where it measures the
// baseline between ANT1 (master) and ANT2 (slave) and reports its true heading
// as $GNTHS (manual 3.5, 7.2.10) and as $GNHPR with pitch and roll (7.4.9).
// Both sentences are UM982-only; a UM980 rejects them.
//
// Heading is the angle from true north to the ANT1 -> ANT2 baseline, clockwise,
// so which way the rover points depends on which antenna is in front - see
// HARDWARE.md.
#ifndef GNSS_INIT_UM982
#define GNSS_INIT_UM982 0
#endif

// Fixed baseline length between the two antennas, in centimetres, and the
// tolerable error on it (manual 4.17 CONFIG HEADING LENGTH). The engine uses
// it as a constraint, which is what makes the heading repeatable.
//
// 0 = do not send the command and let the receiver measure the baseline itself.
// That is the honest default: a wrong length is worse than none, because the
// engine then trusts a number that is not true. Set it to the measured
// distance between the two antenna phase centres once you know it.
#ifndef GNSS_UM982_BASELINE_CM
#define GNSS_UM982_BASELINE_CM 0
#endif

// UBX-CFG-NAV5 dynamic model: 0 portable, 2 stationary, 3 pedestrian,
// 4 automotive, 5 sea, 6 airborne <1g. Pedestrian is the honest default for a
// pole that is carried between points; stationary filters harder but lets the
// solution lag while the pole moves.
#ifndef GNSS_UBX_DYNMODEL
#define GNSS_UBX_DYNMODEL 3
#endif

// Per-message settle time during UBX init. The receiver answers ACK/NAK in
// milliseconds; the window is generous because a flash write (CFG-CFG) is slow.
#ifndef GNSS_UBX_WAIT_MS
#define GNSS_UBX_WAIT_MS 400
#endif

// Baud probe window per rate during autodetect.
#ifndef GNSS_UBX_PROBE_MS
#define GNSS_UBX_PROBE_MS 600
#endif

// The receiver port this ESP32 UART is wired to - LOG targets and the final
// INTERFACEMODE name it. Not the PC's COM port. Check it in the boot log: the
// receiver answers "Command accepted! Port: COMn." and a mismatch shows up as
// commands that are accepted but land on a port nothing is listening to.
#ifndef GNSS_CMD_PORT
#define GNSS_CMD_PORT "COM3"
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
