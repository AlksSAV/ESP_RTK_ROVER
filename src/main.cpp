// ESP_RTK_ROVER - transparent phone <-> UART bridge for an RTK GNSS receiver.
//
//   GNSS TX --> RX pin --> UART --> BLE / Wi-Fi --> client   (NMEA)
//   GNSS RX <-- TX pin <-- UART <-- BLE / Wi-Fi <-- client   (RTCM3 corrections)
//
// Byte-transparent: never parses, reframes or waits for line endings, so binary
// RTCM3 passes through intact. Both transports run at once and the uplink is
// duplicated to each - see bridge.h.

#include <Arduino.h>
#include <esp_task_wdt.h>
#include <esp_system.h>

#include "battery.h"
#include "bridge.h"
#include "config.h"
#include "gnss_fix.h"
#include "gnss_init.h"
#include "gnss_settings.h"
#include "status_led.h"
#if USE_NTRIP
#include "ntrip_client.h"
#endif
#if USE_NMEA_SIM
#include "nmea_sim.h"
#endif

static HardwareSerial GnssSerial(GNSS_UART_NUM);

// Write RTCM3 directly to the GNSS UART - used by the NTRIP client.
void gnssUartWrite(const uint8_t *data, size_t len) { GnssSerial.write(data, len); }

static uint32_t bytesToPhone = 0;
static uint32_t bytesToGnss = 0;

// ---------------------------------------------------------------------------
// USB NMEA output - the PC side of the rover
// ---------------------------------------------------------------------------
// The XIAO's USB-C port is a USB-Serial-JTAG controller, so the PC sees it as a
// COM port (COMx on Windows, /dev/ttyACM0 on Linux). With
// ARDUINO_USB_CDC_ON_BOOT that port is the debug console; with the usbNmea
// flag set in the dashboard it becomes an NMEA output instead, and the console
// goes quiet so the port carries nothing but sentences.
//
// One port, one owner: a reader that wants a clean NMEA stream cannot tolerate
// [STAT] lines and boot logs in the middle of it, so the two modes are
// exclusive rather than multiplexed. The flag is read once at boot and applied
// before the receiver init sequence runs, because that sequence is the first
// thing that logs.
static bool usbNmeaEnabled = false;

// Every translation unit gates its DBG() on usbNmeaMuted(), so the console is
// silent from the first boot line onwards once the port belongs to NMEA. That
// state is latched inside gnss_settings by usbNmeaLoad() - see usbNmeaApply().
#if DEBUG_USB
#define DBG(...)                  \
  do {                            \
    if (!usbNmeaMuted())          \
      Serial.printf(__VA_ARGS__); \
  } while (0)
#else
#define DBG(...) ((void)0)
#endif

// Write the NMEA uplink to the USB port when it is configured for it.
// Returns false when the port is busy - the caller keeps the data and retries,
// exactly as bridgeWrite() does for a congested BLE link.
static bool usbNmeaWrite(const uint8_t *data, size_t len) {
  if (!usbNmeaEnabled) return true;
  return Serial.write(data, len) == len;
}

// The port has to be opened before the receiver init sequence runs, because
// that sequence logs through DBG() and would otherwise write into a port that
// has already been handed to NMEA. Loading the flag here mutes the console
// before the first line of the boot log.
static void usbNmeaApply() { usbNmeaLoad(&usbNmeaEnabled); }

// Kept for the whole run: an init fault has to stay visible in the LED pattern
// and in the periodic stats line, not scroll away with the boot log.
static GnssInitStatus gnssStatus = {GNSS_INIT_SKIPPED, 0, 0};

// The dashboard asks which chip was found; the answer is what boot-time
// autodetection left in gnssStatus.
const GnssInitStatus &gnssInitStatus() { return gnssStatus; }

// ---------------------------------------------------------------------------
// Status LED
// ---------------------------------------------------------------------------
// The LED reports the receiver's own solution, read passively from GGA (see
// gnss_fix.cpp) - the LED sits on the pole, so "how good is the fix" is the
// only question worth answering there. The part has only its three primaries
// and only two rhythms are used, which is exactly six cells for six states:
// colour gives the category, steady or blinking gives the sub-state.
//   rtk fixed → green steady  (RTK working)
//   float     → green blink   (RTK working, not resolved yet)
//   single    → blue steady   (works, but not RTK)
//   warn      → blue blink    (works, but init rejected some commands)
//   no fix    → red blink     (searching - the normal cold-start state)
//   no reply  → red steady    (receiver silent - wiring, power or a dead unit)
// Red steady rather than red blinking is deliberate: an unlit pole would read
// as a broken build, and a cold start that blinks red for a few seconds is not
// an alarm.
enum LedPattern : uint8_t {
  LED_PATTERN_FIXED,
  LED_PATTERN_FLOAT,
  LED_PATTERN_SINGLE,
  LED_PATTERN_NO_FIX,
  LED_PATTERN_WARN,
  LED_PATTERN_NO_REPLY,
};

#if USE_STATUS_LED
static inline void ledSet(bool on) {
#if defined(LED_BUILTIN)
#if LED_ACTIVE_LOW
  digitalWrite(LED_BUILTIN, on ? LOW : HIGH);
#else
  digitalWrite(LED_BUILTIN, on ? HIGH : LOW);
#endif
#else
  (void)on;
#endif
}
static void ledInit() {
#if defined(LED_BUILTIN)
  pinMode(LED_BUILTIN, OUTPUT);
#endif
  rgbLedInit();
  ledSet(false);
}

// Colour for the same pattern: green is RTK, blue is "working, but not RTK",
// red is "no solution". Each pair is told apart by the rhythm in ledTask().
static RgbColor colorForPattern(LedPattern p) {
  switch (p) {
    case LED_PATTERN_FIXED:
    case LED_PATTERN_FLOAT:
      return RGB_GREEN;
    case LED_PATTERN_SINGLE:
    case LED_PATTERN_WARN:
      return RGB_BLUE;
    default:  // NO_FIX, NO_REPLY
      return RGB_RED;
  }
}

// An init fault is latched and survives both a later fix and a client
// connecting: the receiver did not answer at boot, and a phone showing up does
// not repair that. Everything else is recomputed from the live GGA stream.
static bool faultLatched = false;
static LedPattern faultPattern = LED_PATTERN_WARN;

static void ledSetPattern(LedPattern p) {
  faultLatched = true;
  faultPattern = p;
}

static LedPattern patternForFix(GnssFix fix) {
  switch (fix) {
    case GNSS_FIX_FIXED:
      return LED_PATTERN_FIXED;
    case GNSS_FIX_FLOAT:
      return LED_PATTERN_FLOAT;
    case GNSS_FIX_SINGLE:
      return LED_PATTERN_SINGLE;
    default:
      return LED_PATTERN_NO_FIX;
  }
}

static void ledTask() {
  const uint32_t t = millis();
  const LedPattern p =
      faultLatched ? faultPattern : patternForFix(gnssFixState());

  // Steady: FIXED (the fix you can stake out with), SINGLE (a position, but
  // not an RTK one) and NO_REPLY (nothing to wait for - go and look at the
  // wiring). Everything else blinks: that state is still moving.
  const bool steady = p == LED_PATTERN_FIXED || p == LED_PATTERN_SINGLE ||
                      p == LED_PATTERN_NO_REPLY;
  const bool on = steady ||
                  (t % LED_BLINK_PERIOD_MS) < (LED_BLINK_PERIOD_MS / 2);

  // loop() calls this on every pass, so write only when the output changes.
  // Unconditional PWM writes would cost three LEDC calls tens of thousands of
  // times a second, in the same loop that pumps the UART.
  const RgbColor color = on ? colorForPattern(p) : RGB_OFF;
  static bool lastOn = false;
  static RgbColor lastColor = RGB_OFF;
  if (on == lastOn && color == lastColor) return;
  lastOn = on;
  lastColor = color;

  ledSet(on);
  rgbLedShow(color);
}
#else
static void ledInit() {}
static void ledTask() {}
static void ledSetPattern(LedPattern) {}
#endif

// ---------------------------------------------------------------------------
// Uplink source: the GNSS UART, or the simulator when USE_NMEA_SIM is set
// ---------------------------------------------------------------------------
#if USE_NMEA_SIM
static bool gnssHas(void) { return nmeaSimAvailable() > 0; }
static uint8_t gnssGet(void) { return (uint8_t)nmeaSimRead(); }
#else
static bool gnssHas(void) { return GnssSerial.available() > 0; }
static uint8_t gnssGet(void) { return (uint8_t)GnssSerial.read(); }
#endif

// ---------------------------------------------------------------------------
// Uplink: GNSS -> clients
// ---------------------------------------------------------------------------
static bool pumpUplink() {
  static uint8_t buf[BRIDGE_CHUNK];
  static size_t len = 0;
  static uint32_t lastByte = 0;

  // Nobody listening: drain the source anyway so it never overflows and
  // resumes mid-sentence when a client does connect. The bytes still go
  // through the fix reader - the LED has to work on a rover nobody is
  // connected to.
  //
  // The USB NMEA output counts as a listener: a rover plugged into a PC with
  // no phone attached is the normal case for that mode, and it must not be
  // drained into the sink.
  if (!bridgeReady() && !usbNmeaEnabled) {
    bool had = false;
    uint8_t sink[64];
    while (gnssHas()) {
      size_t n = 0;
      while (n < sizeof(sink) && gnssHas()) sink[n++] = gnssGet();
      if (n == 0) break;
      gnssFixFeed(sink, n);
      had = true;
    }
    len = 0;
    return had;
  }

  size_t limit = bridgeMaxChunk();
  if (limit > sizeof(buf)) limit = sizeof(buf);

  while (gnssHas() && len < limit) {
    const uint8_t b = gnssGet();
    // Fed here, byte by byte, and not from buf: a chunk the transport refuses
    // stays in buf and is retried, and the same GGA must not be counted twice.
    gnssFixFeed(&b, 1);
    buf[len++] = b;
    lastByte = millis();
  }

  if (len == 0) return false;

  // Send a full chunk at once; hold a partial one briefly in case the rest of
  // the burst is still arriving.
  if (len < limit && (millis() - lastByte) < UPLINK_FLUSH_MS) return true;

  if (bridgeWrite(buf, len)) {
    // The USB port is a third destination for the same bytes, and it is not
    // part of bridgeReady(): a rover with no phone attached still has to feed a
    // PC. A full port drops the chunk rather than stalling the whole bridge -
    // the same trade the BLE link makes when its notify queue is full.
    usbNmeaWrite(buf, len);
    bytesToPhone += len;
    len = 0;
  } else {
    delay(2);  // transport congested - keep the data, retry next loop
  }
  return true;
}

// ---------------------------------------------------------------------------
// Downlink: clients -> GNSS
// ---------------------------------------------------------------------------
static bool pumpDownlink() {
#if USE_NMEA_SIM
  return false;  // no receiver to talk to
#else
  uint8_t buf[BRIDGE_CHUNK];

  size_t room = GnssSerial.availableForWrite();
  if (room == 0) return false;  // let the UART drain, come back next loop
  if (room > sizeof(buf)) room = sizeof(buf);

  size_t n = bridgeRead(buf, room);
  if (n == 0) return false;

  GnssSerial.write(buf, n);
  bytesToGnss += n;
  return true;
#endif
}

// ---------------------------------------------------------------------------
// 1 PPS input (optional)
// ---------------------------------------------------------------------------
// The receiver's time pulse is a hardware signal, so it cannot travel over the
// byte-transparent Bluetooth bridge. Counting it here and reporting the rate on
// the USB console keeps the bridge pure while still making the timing reference
// verifiable: ~1.000 Hz means the receiver locked and PPSCONTROL took effect.
#if USE_PPS
static volatile uint32_t ppsEdges = 0;

static void IRAM_ATTR ppsIsr() { ppsEdges += 1; }

static void ppsInit() {
  pinMode(PIN_PPS, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_PPS), ppsIsr, RISING);
}

static uint32_t ppsSnapshot() {
  noInterrupts();
  uint32_t val = ppsEdges;
  interrupts();
  return val;
}
#else
static void ppsInit() {}
static uint32_t ppsSnapshot() { return 0; }
#endif

// ---------------------------------------------------------------------------
// Task watchdog - protects loop() from BLE/UART hangs
// ---------------------------------------------------------------------------
#if USE_TASK_WDT
static void watchdogInit() {
  // Reconfigure the TWDT: enable loopTask monitoring, keep panic→reboot.
  esp_task_wdt_config_t cfg = {
      .timeout_ms = TASK_WDT_TIMEOUT_MS,
      .idle_core_mask = 0,        // do NOT watch idle task (normal during NMEA streaming)
      .trigger_panic = true       // matches CONFIG_TASK_WDT_PANIC
  };
  esp_task_wdt_reconfigure(&cfg);

  // Subscribe loopTask explicitly.
  // Arduino core creates the task with WDT disabled (loopTaskWDTEnabled=false)
  // because setup() blocks ~13 s on receiver init and would trip the timer.
  if (esp_task_wdt_add(NULL) != ESP_OK) {
    DBG("[SYS] WDT subscribe failed - loop() is unprotected\n");
  } else {
    DBG("[SYS] watchdog %u ms\n", TASK_WDT_TIMEOUT_MS);
  }
}
static void watchdogFeed() {
  esp_task_wdt_reset();
}
#else
static void watchdogInit() {}
static void watchdogFeed() {}
#endif

// ---------------------------------------------------------------------------
#if DEBUG_USB
// Written straight to the port rather than through DBG(): the stats line is
// console-only by definition, and printStats() is never called while the port
// belongs to NMEA (see the guard in loop()).
static void printStats() {
  static uint32_t last = 0;
  static uint32_t upPrev = 0, downPrev = 0;
#if USE_PPS
  static uint32_t ppsPrev = 0;
#endif

  uint32_t now = millis();
  if (now - last < DEBUG_STATS_MS) return;

  float secs = (now - last) / 1000.0f;
  last = now;

  Serial.printf("[STAT] %s %s  up %.0f B/s (%lu)  down %.0f B/s (%lu)",
                bridgeName(), bridgeReady() ? "linked" : "waiting",
                (bytesToPhone - upPrev) / secs, (unsigned long)bytesToPhone,
                (bytesToGnss - downPrev) / secs, (unsigned long)bytesToGnss);

  // The fix is what the LED shows, so it belongs in the same line: when the LED
  // and the app disagree, this says which one is reading the stream.
  Serial.printf("  fix %s", gnssFixName(gnssFixState()));

  // Pack voltage and the charge estimate, coloured the same way the dashboard
  // colours it: LOW and CRIT are the agreed thresholds, not an alarm.
  if (batteryVoltage() > 0.0f) {
    Serial.printf("  bat %.2f V (%u%%)", batteryVoltage(),
                  (unsigned)batteryPercent());
    const BatteryLevel lvl = batteryLevel();
    if (lvl == BATTERY_LEVEL_LOW)
      Serial.printf(" LOW");
    else if (lvl == BATTERY_LEVEL_CRITICAL)
      Serial.printf(" CRIT");
  }

#if USE_PPS
  // Snapshot first: the ISR keeps running while the line is being formatted.
  uint32_t edges = ppsSnapshot();
  Serial.printf("  pps %.2f Hz (%lu)", (edges - ppsPrev) / secs,
                (unsigned long)edges);
  ppsPrev = edges;
#endif

  if (gnssStatus.result == GNSS_INIT_NO_REPLY)
    Serial.printf("  GNSS NO REPLY");
  else if (gnssStatus.result == GNSS_INIT_WARN)
    Serial.printf("  GNSS WARN rejected=%u", gnssStatus.rejected);

  Serial.printf("\n");

  upPrev = bytesToPhone;
  downPrev = bytesToGnss;
}
#endif

// ---------------------------------------------------------------------------
void setup() {
  ledInit();

  // Before anything logs: the flag decides whether this port is a console or an
  // NMEA output, and the receiver init below is the first thing that writes to
  // it. The port is opened either way - an NMEA reader needs it enumerated.
  usbNmeaApply();

#if DEBUG_USB
  Serial.begin(115200);  // UART0 / USB console, separate from the GNSS UART
  // On USB-CDC boards the port only appears once the host enumerates it, well
  // after boot. Without this the whole receiver init log is written into the
  // void. Bounded, so a board running headless still starts.
  for (uint32_t t0 = millis(); !Serial && millis() - t0 < 1500;) delay(10);
#endif

#if USE_NMEA_SIM
  // No receiver, no UART, no init sequence: the simulator is the uplink.
  gnssStatus.result = GNSS_INIT_SKIPPED;
  nmeaSimBegin();
#else
  GnssSerial.setRxBufferSize(UART_RX_BUF);
  GnssSerial.setTxBufferSize(UART_TX_BUF);
  GnssSerial.begin(GNSS_BAUD, SERIAL_8N1, PIN_GNSS_RX, PIN_GNSS_TX);
#endif

  // A WDT reset is the one fault a field user cannot see after the fact: the
  // board comes back looking healthy. Say what rebooted it, once, at boot.
  if (esp_reset_reason() == ESP_RST_TASK_WDT)
    DBG("\n[SYS] previous run ended by watchdog reset (loop() hung)\n");

  // Before the link, not after: the receiver echoes its replies, and a phone
  // that connected early would otherwise be fed the whole command transcript.
#if !USE_NMEA_SIM
  gnssStatus = gnssInit(GnssSerial);
#endif

  // After init: PPSCONTROL has been sent by now, so a receiver that supports it
  // starts pulsing while the ISR is already counting.
  ppsInit();

  // The battery reading is independent of the receiver, so it is taken first -
  // by the time the first [STAT] line prints, the charge is already known.
  batteryBegin();

  // Latch a failed init; a healthy receiver needs no latch - from here the LED
  // follows the GGA stream, starting at "no fix" until the first sentence.
  if (gnssStatus.result == GNSS_INIT_NO_REPLY)
    ledSetPattern(LED_PATTERN_NO_REPLY);
  else if (gnssStatus.result == GNSS_INIT_WARN)
    ledSetPattern(LED_PATTERN_WARN);

  bridgeBegin();

#if USE_NTRIP
  // Start the NTRIP client after the bridge is up - it needs Wi-Fi STA.
  ntripBegin();
#endif

  // Subscribe loopTask to TWDT after init completes (init blocks ~13 s and
  // would trip the watchdog).  Must happen before the loop starts.
  watchdogInit();

  DBG("\n[SYS] %s via %s - %s", linkDeviceName(), bridgeTransports(),
#if USE_NMEA_SIM
      "NMEA SIMULATOR (no receiver)");
#else
      "UART1");
#endif
#if !USE_NMEA_SIM
  // The receiver reports the baud it was left at; GNSS_BAUD is the fallback
  // when init was skipped (simulator, or every protocol compiled out).
  DBG(" - UART%d @ %lu (RX=GPIO%d, TX=GPIO%d)", GNSS_UART_NUM,
      gnssStatus.baud ? (unsigned long)gnssStatus.baud
                      : (unsigned long)GNSS_BAUD,
      PIN_GNSS_RX, PIN_GNSS_TX);
#endif
  if (gnssStatus.result == GNSS_INIT_WARN)
    DBG(" - init WARN (rejected=%u, noReply=%u)\n", gnssStatus.rejected,
        gnssStatus.noReply);
  else if (gnssStatus.result == GNSS_INIT_NO_REPLY)
    DBG(" - init NO REPLY (receiver not answering)\n");
  else
    DBG("\n");
}

void loop() {
  // Feed the task watchdog before we reach for the BLE/UART calls.
  // If loop() hangs on a BLE notify() or a dead UART, the TWDT will
  // force a reboot so the rover comes back on its own.
  watchdogFeed();

#if USE_NMEA_SIM
  nmeaSimTick();
#endif

  bool busy = pumpUplink();
  busy |= pumpDownlink();

  // Pump the HTTP / WebSocket state machines. Cheap with no clients and
  // never blocking - handleClient() yields rather than waiting.
  bridgeFeed();

#if USE_NTRIP
  ntripFeed();
  if (const char *gga = gnssLastGga()) ntripFeedGga(gga);
#endif

  batteryTick();
  ledTask();
#if DEBUG_USB
  // The port belongs to NMEA while usbNmeaEnabled: a [STAT] line in the middle
  // of a sentence stream is noise to the reader on the other end.
  if (!usbNmeaEnabled) printStats();
#endif

  // Yield when there is nothing to move. A tight loop() starves the idle task
  // on this core, which eventually trips the task watchdog. 1 ms is far below
  // the UPLINK_FLUSH_MS window, so it costs no throughput.
  if (!busy) vTaskDelay(pdMS_TO_TICKS(1));
}
