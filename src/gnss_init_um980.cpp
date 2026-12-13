// Unicore UM980 / UM982 (NebulasIV) - configure as an RTK rover over the same
// UART the bridge then uses. ASCII counterpart of gnss_init.cpp (ComNav K803)
// and the UBX one in gnss_init_ubx.cpp.
//
// Command reference: Unicore N4 Reference Commands Manual V2 EN R1.13
// (UM980/UM981/UM982), plus what the shipped units were measured to do.
// Commands marked (manual) are quoted from that manual; those marked (field)
// come from a real UM980 R4.10Build25621.
//
// What the sequence does:
//   * finds the receiver's current baud by asking for VERSION,
//   * moves the configured port to GNSS_BAUD,
//   * clears every log already running on that port,
//   * puts the unit back into rover mode, so a leftover base setting cannot
//     keep it from ever fixing,
//   * NMEA GGA/RMC/GSV/GST/GSA/VTG/ZDA at 1 Hz,
//   * 1 PPS on the time pulse output (USE_PPS),
//   * saves the configuration to flash.
//
// With GNSS_INIT_UM982 the same sequence additionally switches the receiver to
// dual-antenna heading mode (MODE HEADING2) and asks for the two heading
// sentences; see the #if GNSS_INIT_UM982 blocks below.
//
// RTCM3 corrections need no setup at all: the receiver identifies the RTCM
// format on its own ("The receiver can automatically identify RTCM format, so
// users do not need to specify the type of RTCM", manual 3.1), so the bytes a
// phone writes into the UART reach the RTK engine as they are.

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "gnss_init.h"

#if GNSS_INIT_UM980 || GNSS_INIT_UM982

#if DEBUG_USB
#define DBG(...) Serial.printf(__VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

// Stringify a number so a baseline length can be concatenated into a command.
#define STR_(x) #x
#define STR(x) STR_(x)

// What the boot log calls this unit, so one image cannot describe a UM980 as a
// UM982 or hide the fact that the heading engine is in the picture.
#if GNSS_INIT_UM982
#define GNSS_MODEL "UM982"
#define GNSS_ROLE "dual-antenna heading rover"
#else
#define GNSS_MODEL "UM980"
#define GNSS_ROLE "RTK rover"
#endif

namespace {

// What the receiver did in answer to one command. Silence is a real outcome
// here, not a gap in the log: it is the only sign a dead UART link gives.
enum Reply : uint8_t { REPLY_NONE, REPLY_OK, REPLY_REJECTED };

// maxRetries — how many times to retry a command that returns no reply. A
// command answered "PARSING FAILED" proves the UART is alive and the command is
// genuinely unsupported, so REJECTED never triggers a retry.
// retryDelayMs — extra settle time before a retry: the flash write behind
// SAVECONFIG leaves the unit busy for a moment (field).
struct Cmd {
  const char *text;
  bool expectReply;
  uint8_t maxRetries;
  uint16_t retryDelayMs;
};

static const Cmd kCommands[] = {
    // Drop whatever the receiver was already streaming. Without it a binary log
    // left over from a previous configuration shares the UART with the NMEA the
    // phone is about to receive.
    {"UNLOG", true, 1, 0},  // (manual 1.1) stop every output on the port in use

#if GNSS_INIT_UM982
    // Dual-antenna heading. FIXLENGTH: the two antennas are bolted to the same
    // frame, so the baseline is constant and the engine constrains the solution
    // with it (manual 3.5). Without this line the receiver reports no heading
    // at all and the two sentences below are never emitted.
    //
    // MODE is a single switch - BASE / ROVER / HEADING2 - and the last command
    // wins, so MODE ROVER SURVEY is deliberately NOT sent first: it would be
    // overwritten here, and the heading profile has no SURVEY variant of its
    // own (manual 3.5 lists FIXLENGTH, STATIC, VARIABLELENGTH, LOWDYNAMIC,
    // TRACTOR). This line also takes a unit out of base mode.
    {"MODE HEADING2 FIXLENGTH", true, 1, 0},  // (manual 3.5) UM982 only

#if GNSS_UM982_BASELINE_CM > 0
    // Measured baseline length in centimetres (manual 4.17). A wrong length is
    // worse than none - the engine then trusts a number that is not true - so
    // config.h ships 0 and the receiver measures the baseline itself.
    {"CONFIG HEADING LENGTH " STR(GNSS_UM982_BASELINE_CM), true, 1, 0},
#endif
#else
    // A unit left in base mode never fixes. MODE ROVER clears that; SURVEY is
    // the UM980 default profile anyway (manual 3.1), so the bare form is used -
    // it is the one measured on a shipped unit (field).
    {"MODE ROVER", true, 1, 0},
#endif

    // 1 Hz NMEA. The short form is the UM980 one: "<message> [COMn] <rate>",
    // e.g. "GPGGA COM2 1" (manual 7.2.x). Each sentence is emitted for every
    // constellation the receiver tracks - GGA comes out as $GNGGA, GSV as a
    // $GPGSV/$GLGSV/... family - so one command per sentence type is enough.
    {"GPGGA " GNSS_UM980_PORT " 1", true, 1, 0},
    {"GPRMC " GNSS_UM980_PORT " 1", true, 1, 0},
    {"GPGSV " GNSS_UM980_PORT " 1", true, 1, 0},
    {"GPGST " GNSS_UM980_PORT " 1", true, 1, 0},
    {"GPGSA " GNSS_UM980_PORT " 1", true, 1, 0},
    {"GPVTG " GNSS_UM980_PORT " 1", true, 1, 0},
    {"GPZDA " GNSS_UM980_PORT " 1", true, 1, 0},

#if GNSS_INIT_UM982
    // True heading of the ANT1 -> ANT2 baseline. THS is the standard NMEA
    // sentence for it - it replaced HDT in NMEA 0183 4.10 (manual 7.2.10) - so
    // an app that knows heading can read it without a proprietary log.
    // UM982 only: a UM980 rejects the sentence.
    {"GPTHS " GNSS_UM980_PORT " 1", true, 1, 0},

    // Heading, pitch and roll in one sentence (manual 7.4.9). Not standard
    // NMEA, and no GIS app parses it - it is what the dashboard reads for the
    // tilt. UM982 only.
    {"GPHPR " GNSS_UM980_PORT " 1", true, 1, 0},
#endif

#if USE_PPS
    // 1 Hz, 100 ms high, rising edge, GPS time base (manual 4.30). A unit
    // without PPS support answers a parse error; that lands in the WARN count
    // on purpose, so the missing time reference is visible at boot.
    {"CONFIG PPS ENABLE GPS POSITIVE 100000 1000 0 0", true, 1},
#endif

#if GNSS_INIT_UM982
    // Read the operating mode back before saving (manual 3.2). MODE is a single
    // switch, so this is what proves the receiver is actually in HEADING2 with
    // the intended heading profile rather than still in BASE or ROVER: the
    // answer lands in the boot log as "#MODE,...,MODE HEADING2,HEADINGMODE
    // FIXLENGTH,...".
    {"MODE", true, 1, 0},
#endif

    // Last, and the slowest answer in the sequence: the flash write takes a
    // moment, after which the unit may swallow the next request (field). The
    // retry below covers that window.
    {"SAVECONFIG", true, 2, 500},  // (manual 1.1) persist the configuration
};

static char resp[1024];  // VERSION answers with the whole firmware banner

// A rejected command answers with a parse error. Shipped firmware spells it
// "PARSING FAILD" in places (field), so the prefix is matched, not the word.
static bool isRejected(const char *resp) {
  return strstr(resp, "PARSING FAIL") != nullptr ||
         strstr(resp, "ERROR") != nullptr;
}

// Send one command and collect for the whole window rather than stopping at the
// first newline: the receiver may still be emitting a log while it answers.
static Reply sendCmd(HardwareSerial &ser, const char *cmd, uint32_t waitMs) {
  while (ser.available()) ser.read();

  ser.write((const uint8_t *)cmd, strlen(cmd));
  ser.write((const uint8_t *)"\r\n", 2);
  ser.flush();
  DBG("[>] %s\n", cmd);

  size_t n = 0;
  const uint32_t deadline = millis() + waitMs;
  while ((int32_t)(millis() - deadline) < 0) {
    while (ser.available()) {
      int c = ser.read();
      if (n < sizeof(resp) - 1) resp[n++] = (char)c;
    }
    delay(2);
  }
  resp[n] = '\0';
  while (n && (resp[n - 1] == '\r' || resp[n - 1] == '\n' || resp[n - 1] == ' '))
    resp[--n] = '\0';

  DBG("[<] %s\n", n ? resp : "(no response)");

  if (!n) return REPLY_NONE;
  if (isRejected(resp)) {
    DBG("    ^^ REJECTED: %s\n", cmd);
    return REPLY_REJECTED;
  }
  return REPLY_OK;
}

// VERSION is the one command that proves the UART is alive and speaking ASCII at
// this baud. It answers with a banner carrying the model and the firmware build
// ("#VERSION,98,...;UM980,R4.10Build25621,...", field), which is also what the
// boot log wants to see.
static bool probeAlive(HardwareSerial &ser, uint32_t waitMs) {
  return sendCmd(ser, "VERSION", waitMs) != REPLY_NONE;
}

}  // namespace

GnssInitStatus gnssInit(HardwareSerial &ser) {
  GnssInitStatus st{};
  st.result = GNSS_INIT_OK;

  DBG("\n[GNSS] %s rover init on %s\n", GNSS_MODEL, GNSS_UM980_PORT);

  // ---- 1. find the receiver -------------------------------------------------
  // A UM980 turns up at 115200 after RESET (manual 1.1: RESET restores the baud
  // rate to 115200) and at whatever UPrecise last wrote, so the other standard
  // rates are tried too. The one that answers is kept, and the port is moved to
  // GNSS_BAUD below.
  static const uint32_t kBauds[] = {GNSS_BAUD, 38400, 9600, 57600, 19200,
                                    230400};
  uint32_t found = 0;
  for (size_t i = 0; i < sizeof(kBauds) / sizeof(kBauds[0]); ++i) {
    ser.updateBaudRate(kBauds[i]);
    delay(50);
    while (ser.available()) ser.read();
    // Two attempts per rate: the receiver boots its own firmware in a second or
    // two, and one lost answer must not condemn a healthy unit.
    for (uint8_t t = 0; t < 2 && !found; ++t) {
      if (probeAlive(ser, GNSS_CMD_WAIT_MS)) found = kBauds[i];
    }
    if (found) break;
  }

  if (!found) {
    st.result = GNSS_INIT_NO_REPLY;
    st.noReply = 1;
    DBG("[GNSS] NO REPLY - nothing on UART1 at any standard rate, init "
        "aborted\n");
    return st;
  }
  DBG("[GNSS] receiver answered at %lu baud\n", (unsigned long)found);

  // ---- 2. move the port to GNSS_BAUD ---------------------------------------
  // Only when it differs: the command itself is sent at the rate the receiver
  // is on now, and the ESP32 follows it afterwards.
  if (found != (uint32_t)GNSS_BAUD) {
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "CONFIG %s %d 8 n 1", GNSS_UM980_PORT,
             GNSS_BAUD);  // (manual 4.1) baud rate and framing
    if (sendCmd(ser, cmd, GNSS_CMD_WAIT_MS) == REPLY_NONE) ++st.rejected;
    delay(300);
    while (ser.available()) ser.read();
    ser.updateBaudRate(GNSS_BAUD);
    delay(150);
    if (!probeAlive(ser, GNSS_CMD_WAIT_MS)) {
      // The receiver did not come up at the new rate - go back rather than
      // leave the bridge talking to a port nobody answers on.
      ser.updateBaudRate(found);
      delay(50);
    }
  }

  // ---- 3. rover configuration ----------------------------------------------
  for (size_t i = 0; i < sizeof(kCommands) / sizeof(kCommands[0]); ++i) {
    const Cmd &cmd = kCommands[i];

    // Only silence is retried. A command answered with a parse error proves the
    // UART is alive - the receiver parses ASCII but does not support this
    // command, so repeating it only costs another settle window.
    Reply r = REPLY_NONE;
    for (uint8_t sent = 0; sent < cmd.maxRetries; ++sent) {
      r = sendCmd(ser, cmd.text, GNSS_CMD_WAIT_MS);
      if (r != REPLY_NONE) break;
      if (cmd.retryDelayMs) delay(cmd.retryDelayMs);
    }

    if (r == REPLY_REJECTED) ++st.rejected;
    else if (r == REPLY_NONE && cmd.expectReply) ++st.noReply;
  }

  while (ser.available()) ser.read();  // drop the echo tail before bridging

  if (st.noReply >= GNSS_INIT_NO_REPLY_THRESHOLD) {
    st.result = GNSS_INIT_NO_REPLY;
    DBG("[GNSS] NO REPLY - %u command(s) unanswered, receiver link is dead\n",
        st.noReply);
  } else if (st.rejected) {
    // Rejected commands are the silent failure mode: NMEA still streams and a
    // GIS app still plots a point, but a refused MODE ROVER leaves the unit in
    // base mode and RTK never fixes.
    st.result = GNSS_INIT_WARN;
    DBG("[GNSS] init done with %u REJECTED command(s)\n", st.rejected);
  } else {
    DBG("[GNSS] init done - %s is a 1 Hz %s on %s\n", GNSS_MODEL, GNSS_ROLE,
        GNSS_UM980_PORT);
  }
  if (st.noReply && st.result != GNSS_INIT_NO_REPLY)
    DBG("[GNSS] %u command(s) got no reply\n", st.noReply);

  return st;
}

#endif  // GNSS_INIT_UM980 || GNSS_INIT_UM982