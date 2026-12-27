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
//   * moves the configured port to the configured baud,
//   * clears every log already running on that port,
//   * puts the unit back into rover mode, so a leftover base setting cannot
//     keep it from ever fixing,
//   * NMEA GGA/RMC/GSA/VTG at the NVS rate, GSV once every 5 s, GST/ZDA at
//     1 Hz,
//   * 1 PPS on the time pulse output (USE_PPS),
//   * saves the configuration to flash.
//
// The model in the VERSION banner decides what else happens: a UM982 is put
// into dual-antenna heading mode (MODE HEADING2) and asked for the two heading
// sentences; a UM980 is only asked for MODE ROVER. The receiver port and the
// target baud come from the NVS settings, so neither needs a rebuild.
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
#define DBG(...)                  \
  do {                            \
    if (!usbNmeaMuted())          \
      Serial.printf(__VA_ARGS__); \
  } while (0)
#else
#define DBG(...) ((void)0)
#endif

namespace {

// What the receiver did in answer to one command. Silence is a real outcome
// here, not a gap in the log: it is the only sign a dead UART link gives.
enum Reply : uint8_t { REPLY_NONE, REPLY_OK, REPLY_REJECTED };

// Which model a command belongs to. The banner answers VERSION, so the choice
// is made at boot rather than at build time.
enum CmdTarget : uint8_t { TGT_ANY, TGT_UM980, TGT_UM982 };

// maxRetries — how many times to retry a command that returns no reply. A
// command answered "PARSING FAILED" proves the UART is alive and the command is
// genuinely unsupported, so REJECTED never triggers a retry.
// retryDelayMs — extra settle time before a retry: the flash write behind
// SAVECONFIG leaves the unit busy for a moment (field).
// fmt — {port} is the receiver port, {period} the NMEA log period in seconds
// ("1" / "0.5" / "0.2" / "0.1"), {rate} the same rate in hertz, {slow} the GSV
// period. The length placeholder is %u, the only %-format left: CONFIG HEADING
// LENGTH takes a bare centimetre count and never shares a command with the
// other two.
//
// fallback — sent once when the command is rejected, and if it lands the
// rejection is not counted. Only GPGSV needs it: manual 7.3 lists 1, 0.5, 0.2,
// 0.1, 0.05 and 0.02 as the accepted rates and never mentions a period slower
// than 1 Hz, so the 5 s period is attempted and 1 Hz kept as the safe fallback.
struct Cmd {
  const char *fmt;
  bool expectReply;
  uint8_t maxRetries;
  uint16_t retryDelayMs;
  uint8_t target;
  bool usesBaseline;
  const char *fallback = nullptr;
};

static const Cmd kCommands[] = {
    // Drop whatever the receiver was already streaming. Without it a binary log
    // left over from a previous configuration shares the UART with the NMEA the
    // phone is about to receive.
    {"UNLOG", true, 1, 0, TGT_ANY, false},  // (manual 1.1) stop every output

    // Dual-antenna heading. FIXLENGTH: the two antennas are bolted to the same
    // frame, so the baseline is constant and the engine constrains the solution
    // with it (manual 3.5). Without this line the receiver reports no heading
    // at all and the sentences below are never emitted.
    //
    // MODE is a single switch - BASE / ROVER / HEADING2 - and the last command
    // wins, so MODE ROVER SURVEY is deliberately NOT sent first: it would be
    // overwritten here, and the heading profile has no SURVEY variant of its
    // own (manual 3.5 lists FIXLENGTH, STATIC, VARIABLELENGTH, LOWDYNAMIC,
    // TRACTOR). This line also takes a unit out of base mode.
    {"MODE HEADING2 FIXLENGTH", true, 1, 0, TGT_UM982, false},  // (manual 3.5)

    // Measured baseline length in centimetres (manual 4.17). A wrong length is
    // worse than none - the engine then trusts a number that is not true - so
    // the setting ships at 0 and the receiver measures the baseline itself.
    {"CONFIG HEADING LENGTH %u", true, 1, 0, TGT_UM982, true},

    // A unit left in base mode never fixes. MODE ROVER clears that; SURVEY is
    // the UM980 default profile anyway (manual 3.1), so the bare form is used -
    // it is the one measured on a shipped unit (field).
    {"MODE ROVER", true, 1, 0, TGT_UM980, false},

    // NMEA at the configured rate. The short form is the UM980 one:
    // "<message> [COMn] <rate>", e.g. "GPGGA COM2 1" (manual 7.2.x). The rate
    // is a period in seconds - 0.5 for 2 Hz, 0.2 for 5 Hz, 0.1 for 10 Hz
    // (manual 7.3) - and each sentence is emitted for every constellation the
    // receiver tracks (GGA comes out as $GNGGA, GSV as a $GPGSV/$GLGSV/...
    // family), so one command per sentence type is enough.
    //
    // GGA, RMC, GSA and VTG follow the configured rate: they are what a GIS
    // app reads for the moving point. GST and ZDA stay at 1 Hz, and GSV is
    // asked for once every 5 seconds - it is the largest frame the receiver
    // emits and it is duplicated per constellation, yet it only feeds the
    // satellite list. A firmware that refuses a period slower than 1 Hz gets
    // GPGSV at 1 Hz from the fallback instead.
    {"GPGGA {port} {period}", true, 1, 0, TGT_ANY, false},
    {"GPRMC {port} {period}", true, 1, 0, TGT_ANY, false},
    {"GPGSV {port} {slow}", true, 1, 0, TGT_ANY, false, "GPGSV {port} 1"},
    {"GPGST {port} 1", true, 1, 0, TGT_ANY, false},
    {"GPGSA {port} {period}", true, 1, 0, TGT_ANY, false},
    {"GPVTG {port} {period}", true, 1, 0, TGT_ANY, false},
    {"GPZDA {port} 1", true, 1, 0, TGT_ANY, false},

    // Native position log for the dashboard. BESTNAVA is the ASCII form of
    // BESTNAV (manual 7.5.22): the engine's own position type, sigmas,
    // correction age and satellites, rather than GGA's coarser verdict. No
    // port argument, as in the manual: the command targets the port it
    // arrived on, which is the one the bridge listens to.
    {"BESTNAVA {period}", true, 1, 0, TGT_ANY, false},

    // True heading of the ANT1 -> ANT2 baseline. THS is the standard NMEA
    // sentence for it - it replaced HDT in NMEA 0183 4.10 (manual 7.2.10) - so
    // an app that knows heading can read it without a proprietary log.
    // UM982 only: a UM980 rejects the sentence. Both follow the configured
    // rate: a heading that lags the position is worse than none on a moving
    // platform.
    {"GPTHS {port} {period}", true, 1, 0, TGT_UM982, false},

    // Heading, pitch and roll in one sentence (manual 7.4.9). Not standard
    // NMEA, and no GIS app parses it - it is what the dashboard reads for the
    // tilt. UM982 only.
    {"GPHPR {port} {period}", true, 1, 0, TGT_UM982, false},

#if USE_PPS
    // 1 Hz, 100 ms high, rising edge, GPS time base (manual 4.30). A unit
    // without PPS support answers a parse error; that lands in the WARN count
    // on purpose, so the missing time reference is visible at boot.
    {"CONFIG PPS ENABLE GPS POSITIVE 100000 1000 0 0", true, 1, 0, TGT_ANY,
     false},
#endif

    // Read the operating mode back before saving (manual 3.2). MODE is a single
    // switch, so this is what proves the receiver is actually in HEADING2 with
    // the intended heading profile rather than still in BASE or ROVER: the
    // answer lands in the boot log as "#MODE,...,MODE HEADING2,HEADINGMODE
    // FIXLENGTH,...". UM982 only - on a UM980 it is a second MODE ROVER.
    {"MODE", true, 1, 0, TGT_UM982, false},

    // Last, and the slowest answer in the sequence: the flash write takes a
    // moment, after which the unit may swallow the next request (field). The
    // retry below covers that window.
    {"SAVECONFIG", true, 2, 500, TGT_ANY, false},  // (manual 1.1) persist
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

// Expand one command. {port} is the receiver port, {period} / {rate} the
// configured NMEA rate, %u the UM982 baseline length.
static void formatCmd(char *out, size_t outLen, const char *fmt,
                      const char *port, uint16_t baselineCm, uint8_t rateHz) {
  if (strstr(fmt, "%u")) snprintf(out, outLen, fmt, (unsigned)baselineCm);
  else gnssFormatCmd(out, outLen, fmt, port, rateHz);
}

}  // namespace

// One-shot probe for the boot dispatcher. Only a Unicore banner answers
// VERSION with "#VERSION"; a ComNav says Invalid, a u-blox answers UBX frames.
bool gnssProbeUnicore(HardwareSerial &ser, uint32_t waitMs) {
  while (ser.available()) ser.read();

  const char *q = "VERSION\r\n";
  ser.write((const uint8_t *)q, strlen(q));
  ser.flush();

  char buf[256];
  size_t n = 0;
  buf[0] = '\0';
  const uint32_t deadline = millis() + waitMs;
  while ((int32_t)(millis() - deadline) < 0) {
    while (ser.available()) {
      const int c = ser.read();
      if (n < sizeof(buf) - 1) buf[n++] = (char)c;
      buf[n] = '\0';
      if (strstr(buf, "#VERSION")) {
        while (ser.available()) ser.read();
        return true;
      }
    }
    delay(2);
  }
  return false;
}

GnssInitStatus gnssInitUnicore(HardwareSerial &ser, const GnssSettings &cfg,
                               uint32_t foundBaud) {
  GnssInitStatus st{};
  st.result = GNSS_INIT_OK;
  st.proto = GNSS_PROTO_UNICORE;

  const char *port = cfg.port[0] ? cfg.port : GNSS_UM980_PORT;
  const uint32_t targetBaud = cfg.baud;
  const uint8_t rateHz = gnssRateSanitize(cfg.rateHz);

  // ---- 1. find the receiver -------------------------------------------------
  // A UM980 turns up at 115200 after RESET (manual 1.1: RESET restores the baud
  // rate to 115200) and at whatever UPrecise last wrote, so the other standard
  // rates are tried too. The one that answers is kept, and the port is moved to
  // targetBaud below. When the dispatcher already found the baud, that probe
  // is reused and VERSION is asked once more for the model.
  uint32_t found = foundBaud;
  if (found) {
    ser.updateBaudRate(found);
    delay(50);
    while (ser.available()) ser.read();
    sendCmd(ser, "VERSION", GNSS_CMD_WAIT_MS);
  } else {
    // 460800 / 921600 are valid Unicore rates (manual V2 EN R1.16 Table 4-3);
    // a UM982 left at 460800 answers nothing below it, so they are scanned too.
    // 115200 is the factory default of a UM960 and has to be scanned as well.
    static const uint32_t kBauds[] = {targetBaud, 115200, 38400, 9600, 57600,
                                      19200,     230400, 460800, 921600};
    for (size_t i = 0; i < sizeof(kBauds) / sizeof(kBauds[0]) && !found; ++i) {
      ser.updateBaudRate(kBauds[i]);
      delay(50);
      while (ser.available()) ser.read();
      // Two attempts per rate: the receiver boots its own firmware in a second
      // or two, and one lost answer must not condemn a healthy unit.
      for (uint8_t t = 0; t < 2 && !found; ++t) {
        if (probeAlive(ser, GNSS_CMD_WAIT_MS)) found = kBauds[i];
      }
    }
  }

  if (!found) {
    st.result = GNSS_INIT_NO_REPLY;
    st.noReply = 1;
    DBG("[GNSS] NO REPLY - nothing on UART1 at any standard rate, init "
        "aborted\n");
    return st;
  }
  DBG("[GNSS] receiver answered at %lu baud\n", (unsigned long)found);

  // The banner names the model ("#VERSION,98,...;UM960,R4.10Build11147,..." or
  // ";UM980,..." / ";UM982,..."), which is what decides rover mode versus
  // dual-antenna heading mode. "UM9" matches the whole Unicore N4 family - the
  // single-antenna UM960 / UM980 and the dual-antenna UM982 - so the banner is
  // labelled correctly and only a UM982 takes the heading branch below.
  char model[8] = "UM980";
  bool isUm982 = false;
  if (const char *m = strstr(resp, "UM9")) {
    memcpy(model, m, 5);
    model[5] = '\0';
    isUm982 = strstr(resp, "UM982") != nullptr;
  }
  strlcpy(st.model, model, sizeof(st.model));
  DBG("[GNSS] Unicore %s rover init on %s (%s)\n", model, port,
      isUm982 ? "dual-antenna heading" : "single antenna");

  // ---- 2. move the port to the configured baud -----------------------------
  // Only when it differs: the command itself is sent at the rate the receiver
  // is on now, and the ESP32 follows it afterwards.
  uint32_t actual = targetBaud;
  if (found != targetBaud) {
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "CONFIG %s %lu 8 n 1", port,
             (unsigned long)targetBaud);  // (manual 4.1) baud and framing
    if (sendCmd(ser, cmd, GNSS_CMD_WAIT_MS) == REPLY_NONE) ++st.rejected;
    delay(300);
    while (ser.available()) ser.read();
    ser.updateBaudRate(targetBaud);
    delay(150);
    if (!probeAlive(ser, GNSS_CMD_WAIT_MS)) {
      // The receiver did not come up at the new rate - go back rather than
      // leave the bridge talking to a port nobody answers on.
      ser.updateBaudRate(found);
      delay(50);
      actual = found;
    }
  }
  st.baud = actual;

  // ---- 3. rover configuration ----------------------------------------------
  for (size_t i = 0; i < sizeof(kCommands) / sizeof(kCommands[0]); ++i) {
    const Cmd &cmd = kCommands[i];

    // UM982-only commands (heading, GPTHS/GPHPR) are skipped on a UM980, and
    // vice versa for MODE ROVER.
    if (cmd.target == TGT_UM982 && !isUm982) continue;
    if (cmd.target == TGT_UM980 && isUm982) continue;
    // A zero baseline is left to the receiver: a wrong length is worse than
    // none, so the command is not sent at all.
    if (cmd.usesBaseline && cfg.baselineCm == 0) continue;

    char line[96];
    formatCmd(line, sizeof(line), cmd.fmt, port, cfg.baselineCm, rateHz);

    // Only silence is retried. A command answered with a parse error proves the
    // UART is alive - the receiver parses ASCII but does not support this
    // command, so repeating it only costs another settle window.
    Reply r = REPLY_NONE;
    for (uint8_t sent = 0; sent < cmd.maxRetries; ++sent) {
      r = sendCmd(ser, line, GNSS_CMD_WAIT_MS);
      if (r != REPLY_NONE) break;
      if (cmd.retryDelayMs) delay(cmd.retryDelayMs);
    }

    // A rejected command may carry a fallback the receiver is known to accept
    // (GPGSV at 1 Hz when a period slower than 1 Hz is refused). The fallback's
    // own outcome becomes the command's: if it lands the rejection was expected
    // behaviour and is not counted, if it is refused too the fault is real.
    if (r == REPLY_REJECTED && cmd.fallback) {
      char alt[96];
      formatCmd(alt, sizeof(alt), cmd.fallback, port, cfg.baselineCm, rateHz);
      r = sendCmd(ser, alt, GNSS_CMD_WAIT_MS);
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
    DBG("[GNSS] init done - %s is a %u Hz RTK rover on %s at %lu baud\n", model,
        (unsigned)rateHz, port, (unsigned long)st.baud);
  }
  if (st.noReply && st.result != GNSS_INIT_NO_REPLY)
    DBG("[GNSS] %u command(s) got no reply\n", st.noReply);

  return st;
}

#endif  // GNSS_INIT_UM980