// Unicore UM980 (NebulasIV) - configure as an RTK rover over the same UART the
// bridge then uses. ASCII counterpart of gnss_init.cpp (ComNav K803) and the
// UBX one in gnss_init_ubx.cpp.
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
// RTCM3 corrections need no setup at all: the receiver identifies the RTCM
// format on its own ("The receiver can automatically identify RTCM format, so
// users do not need to specify the type of RTCM", manual 3.1), so the bytes a
// phone writes into the UART reach the RTK engine as they are.

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "gnss_init.h"

#if GNSS_INIT_UM980

#if DEBUG_USB
#define DBG(...) Serial.printf(__VA_ARGS__)
#else
#define DBG(...) ((void)0)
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

    // A unit left in base mode never fixes. MODE ROVER clears that; SURVEY is
    // the UM980 default profile anyway (manual 3.1), so the bare form is used -
    // it is the one measured on a shipped unit (field).
    {"MODE ROVER", true, 1, 0},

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

#if USE_PPS
    // 1 Hz, 100 ms high, rising edge, GPS time base (manual 4.30). A unit
    // without PPS support answers a parse error; that lands in the WARN count
    // on purpose, so the missing time reference is visible at boot.
    {"CONFIG PPS ENABLE GPS POSITIVE 100000 1000 0 0", true, 1},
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

  DBG("\n[GNSS] UM980 rover init on %s\n", GNSS_UM980_PORT);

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
    DBG("[GNSS] init done - UM980 is a 1 Hz RTK rover on %s\n",
        GNSS_UM980_PORT);
  }
  if (st.noReply && st.result != GNSS_INIT_NO_REPLY)
    DBG("[GNSS] %u command(s) got no reply\n", st.noReply);

  return st;
}

#endif  // GNSS_INIT_UM980