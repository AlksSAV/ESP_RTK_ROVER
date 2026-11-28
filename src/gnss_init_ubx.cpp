// u-blox ZED-F9P - configure as an RTK rover over the same UART the bridge
// then uses. UBX counterpart of gnss_init.cpp (ComNav K803 ASCII).
//
// Target firmware: HPG 1.51 (PROTVER 27.50). The classic CFG-* messages used
// here are marked deprecated in that version but still accepted, and unlike
// CFG-VALSET a single rejected message costs one WARN instead of taking a whole
// batch down with it.
//
// What the sequence does:
//   * finds the receiver's current baud (GNSS_BAUD / 38400 / 9600),
//   * moves UART1 to GNSS_BAUD: UBX + RTCM3 in, UBX + NMEA out,
//   * 1 Hz navigation rate, dynamic model for a carried pole,
//   * NMEA GGA/GSA/GSV/GST/RMC/VTG/ZDA at 1 Hz, GLL off,
//   * 1 PPS on TIMEPULSE (USE_PPS),
//   * clears a leftover base-station TMODE, so the unit is a rover again,
//   * saves the configuration to flash.
//
// The receiver streams NMEA to the phone; RTCM3 corrections written by the
// phone reach the RTK engine through the same port.

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "gnss_init.h"

#if GNSS_INIT_UBX

#if DEBUG_USB
#define DBG(...) Serial.printf(__VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

namespace {

constexpr uint8_t kSync1 = 0xB5;
constexpr uint8_t kSync2 = 0x62;

constexpr uint8_t CLS_ACK = 0x05;
constexpr uint8_t ID_ACK = 0x01;
constexpr uint8_t ID_NAK = 0x00;
constexpr uint8_t CLS_CFG = 0x06;
constexpr uint8_t CLS_MON = 0x0A;
constexpr uint8_t ID_MON_VER = 0x04;

// CFG-PRT payload (20 bytes).
struct CfgPrt {
  uint8_t portId;
  uint8_t reserved0;
  uint16_t txReady;
  uint32_t mode;
  uint32_t baudRate;
  uint16_t inProtoMask;
  uint16_t outProtoMask;
  uint16_t flags;
  uint16_t reserved5;
} __attribute__((packed));

constexpr uint8_t kPortUart1 = 1;
constexpr uint32_t kMode8N1 = 0x000008D0;  // 8 data bits, no parity, 1 stop
// CFG-PRT protocol bits: 0x01 UBX, 0x02 NMEA, 0x04 RTCM2, 0x20 RTCM3, 0x40 SPARTN.
constexpr uint16_t kProtoUbx = 0x0001;
constexpr uint16_t kProtoNmea = 0x0002;
constexpr uint16_t kProtoRtcm3 = 0x0020;

enum CmdResult : uint8_t { CMD_ACK, CMD_NAK, CMD_SILENT };

// MON-VER on HPG 1.51 carries a 30-byte software version, a 10-byte hardware
// version and up to nine 30-byte extension strings - over 300 bytes. A buffer
// sized for the shorter answers of a ROM bootloader silently drops the frame,
// and a real receiver then looks dead.
struct Frame {
  uint8_t cls;
  uint8_t id;
  uint8_t payload[512];
  uint16_t len;
};

void ubxSend(HardwareSerial &ser, uint8_t cls, uint8_t id,
             const uint8_t *payload, uint16_t len) {
  const uint8_t head[4] = {cls, id, (uint8_t)(len & 0xFF),
                           (uint8_t)(len >> 8)};
  uint8_t ckA = 0, ckB = 0;
  for (int i = 0; i < 4; ++i) {
    ckA += head[i];
    ckB += ckA;
  }
  for (uint16_t i = 0; i < len; ++i) {
    ckA += payload[i];
    ckB += ckA;
  }

  ser.write(kSync1);
  ser.write(kSync2);
  ser.write(head, 4);
  if (len) ser.write(payload, len);
  ser.write(ckA);
  ser.write(ckB);
  ser.flush();
}

struct PingResult {
  bool answered;
  size_t bytes;
  uint8_t head[24];  // first bytes seen, for the boot log
  uint8_t headLen;
};

// Reads one complete, checksum-verified UBX frame. Bytes that are not a frame
// (the NMEA stream, a partial one) are skipped. collect counts every byte read
// and keeps the first few, so a silent line, a wrong baud and a foreign
// protocol are told apart instead of guessed.
bool ubxReadFrame(HardwareSerial &ser, uint32_t deadline, Frame &f,
                  PingResult *collect = nullptr) {
  uint8_t state = 0;  // 0 sync1, 1 sync2, 2 head, 3 payload, 4 ckA, 5 ckB
  uint8_t head[4];
  uint8_t hi = 0;
  uint16_t pi = 0;
  uint8_t ckA = 0, ckB = 0;
  uint16_t skip = 0;  // payload bytes of a frame too large to hold

  while ((int32_t)(millis() - deadline) < 0) {
    if (!ser.available()) {
      delay(1);
      continue;
    }
    const uint8_t c = (uint8_t)ser.read();
    if (collect) {
      collect->bytes += 1;
      if (collect->headLen < sizeof(collect->head))
        collect->head[collect->headLen++] = c;
    }

    switch (state) {
      case 0:
        if (c == kSync1) state = 1;
        break;
      case 1:
        if (c == kSync2) state = 2;
        else if (c != kSync1) state = 0;
        break;
      case 2:
        head[hi++] = c;
        if (hi < 4) break;
        f.cls = head[0];
        f.id = head[1];
        {
          const uint16_t len = (uint16_t)head[2] | ((uint16_t)head[3] << 8);
          if (len > sizeof(f.payload)) {  // too large to hold - skip it whole
            skip = len + 2;
            state = 6;
            hi = 0;
            break;
          }
          f.len = len;
        }
        ckA = 0;
        ckB = 0;
        for (int i = 0; i < 4; ++i) {
          ckA += head[i];
          ckB += ckA;
        }
        pi = 0;
        hi = 0;
        state = f.len ? 3 : 4;
        break;
      case 3:
        f.payload[pi++] = c;
        ckA += c;
        ckB += ckA;
        if (pi == f.len) state = 4;
        break;
      case 4:
        state = (c == ckA) ? 5 : 0;
        break;
      case 5:
        if (c == ckB) return true;
        state = 0;
        break;
      case 6:  // payload + checksum of a frame we cannot store
        if (--skip == 0) state = 0;
        break;
    }
  }
  return false;
}

// Sends a message and waits for the ACK or NAK for exactly that class/id.
// Silence is a real outcome here, not a gap in the log: it is the only sign a
// dead or wrongly configured link gives.
CmdResult ubxCommand(HardwareSerial &ser, uint8_t cls, uint8_t id,
                     const uint8_t *payload, uint16_t len,
                     uint32_t waitMs = GNSS_UBX_WAIT_MS,
                     const char *name = nullptr) {
  ubxSend(ser, cls, id, payload, len);

  Frame f;
  const uint32_t deadline = millis() + waitMs;
  CmdResult r = CMD_SILENT;
  while (ubxReadFrame(ser, deadline, f)) {
    if (f.cls != CLS_ACK || f.len < 2) continue;
    if (f.payload[0] != cls || f.payload[1] != id) continue;
    if (f.id == ID_ACK) {
      r = CMD_ACK;
      break;
    }
    if (f.id == ID_NAK) {
      r = CMD_NAK;
      break;
    }
  }
  if (name) DBG("[UBX] %-24s %s\n", name, r == CMD_ACK ? "ACK" : (r == CMD_NAK ? "NAK" : "no answer"));
  return r;
}

// MON-VER poll - proves the UART is alive and speaking UBX at this baud.
PingResult ubxPing(HardwareSerial &ser, uint32_t waitMs, bool verbose) {
  ubxSend(ser, CLS_MON, ID_MON_VER, nullptr, 0);

  PingResult r{};
  Frame f;
  const uint32_t deadline = millis() + waitMs;
  while (ubxReadFrame(ser, deadline, f, &r)) {
    if (f.cls != CLS_MON || f.id != ID_MON_VER) continue;

    if (verbose) {
      char sw[31];
      const size_t n = f.len < 30 ? f.len : 30;
      memcpy(sw, f.payload, n);
      sw[n] = '\0';
      DBG("[UBX] receiver firmware: %s\n", sw);
    }    r.answered = true;
    break;
  }
  return r;
}

// ---- configuration messages ------------------------------------------------

bool setBaud(HardwareSerial &ser, uint32_t baud) {
  CfgPrt p{};
  p.portId = kPortUart1;
  p.mode = kMode8N1;
  p.baudRate = baud;
  p.inProtoMask = kProtoUbx | kProtoRtcm3;
  p.outProtoMask = kProtoUbx | kProtoNmea;
  p.flags = 0;

  // The receiver may switch before it can answer, so no ACK is required: the
  // new rate is verified by pinging there. A port reconfiguration can take a
  // moment, so the ping is retried before the change is called a failure.
  ubxSend(ser, CLS_CFG, 0x00, (const uint8_t *)&p, sizeof(p));
  delay(300);
  while (ser.available()) ser.read();
  ser.updateBaudRate(baud);
  delay(150);
  for (uint8_t i = 0; i < 3; ++i) {
    if (ubxPing(ser, GNSS_UBX_PROBE_MS, false).answered) return true;
    delay(200);
  }
  return false;
}

bool setRate(HardwareSerial &ser, uint16_t periodMs) {
  const uint8_t p[6] = {(uint8_t)(periodMs & 0xFF), (uint8_t)(periodMs >> 8),
                        0x01, 0x00,   // navRate: 1 measurement per solution
                        0x01, 0x00};  // timeRef: GPS time
  return ubxCommand(ser, CLS_CFG, 0x08, p, sizeof(p), GNSS_UBX_WAIT_MS,
                    "CFG-RATE") == CMD_ACK;
}

// CFG-NAV5, mask bit 0 = apply dynModel only, every other field left alone.
bool setDynModel(HardwareSerial &ser, uint8_t dynModel) {
  uint8_t p[36] = {};
  p[0] = 0x01;
  p[2] = dynModel;
  return ubxCommand(ser, CLS_CFG, 0x24, p, sizeof(p), GNSS_UBX_WAIT_MS,
                    "CFG-NAV5") == CMD_ACK;
}

// CFG-MSG (8-byte form): class, id, rateDDC, rateUART1, rateUART2, rateUSB,
// rateSPI, reserved. The 3-byte port-mask form is NAKed by F9P.
bool setMsgRate(HardwareSerial &ser, uint8_t cls, uint8_t id, uint8_t uart1) {
  const uint8_t p[8] = {cls, id, 0, uart1, 0, 0, 0, 0};
  return ubxCommand(ser, CLS_CFG, 0x01, p, sizeof(p)) == CMD_ACK;
}

#if USE_PPS
// CFG-TP5: 1 Hz, 100 ms high, rising edge, locked to GNSS time.
bool setTimePulse(HardwareSerial &ser) {
  uint8_t p[32] = {};
  p[0] = 0;  // tpIdx 0 = TIMEPULSE
  p[1] = 1;  // version

  const uint32_t oneHz = 1;
  memcpy(&p[8], &oneHz, 4);   // freqPeriod
  memcpy(&p[12], &oneHz, 4);  // freqPeriodLock

  // isLength=1: pulseLenRatio is a length in microseconds, 100 ms high.
  const uint32_t lenRatio = 100000u;
  memcpy(&p[16], &lenRatio, 4);
  memcpy(&p[20], &lenRatio, 4);

  // active, lockGnssFreq, lockedOtherSet, isFreq, isLength, alignToTow,
  // polarity 0 = rising edge.
  const uint32_t flags = 0x0000003Fu;
  memcpy(&p[28], &flags, 4);
  return ubxCommand(ser, CLS_CFG, 0x31, p, sizeof(p), GNSS_UBX_WAIT_MS,
                    "CFG-TP5") == CMD_ACK;
}
#endif

// CFG-VALSET: version 0, layers RAM|BBR|Flash, no transaction, then key+value.
// Used for settings whose classic message is rejected on HPG 1.50+.
bool valsetU1(HardwareSerial &ser, uint32_t key, uint8_t value,
              const char *name, uint32_t waitMs = GNSS_UBX_WAIT_MS) {
  uint8_t p[9] = {0x00, 0x07, 0x00, 0x00};
  memcpy(&p[4], &key, 4);
  p[8] = value;
  return ubxCommand(ser, CLS_CFG, 0x8A, p, sizeof(p), waitMs, name) == CMD_ACK;
}

// CFG-TMODE3 with flags 0 = no base position, i.e. plain rover.
bool clearBaseModeLegacy(HardwareSerial &ser) {
  uint8_t p[20] = {};  // version 0, flags 0 = disabled
  return ubxCommand(ser, CLS_CFG, 0x71, p, sizeof(p), GNSS_UBX_WAIT_MS,
                    "CFG-TMODE3") == CMD_ACK;
}

// CFG-TMODE-MODE = 0 (disabled) through CFG-VALSET, the path HPG 1.50+ wants.
bool clearBaseModeValset(HardwareSerial &ser) {
  return valsetU1(ser, 0x20030001u, 0x00, "VALSET TMODE=0");
}

// CFG-HW-ANT-CFG-VOLTCTRL = 1: feed the active antenna's LNA. Without it the
// BT-800D gets no bias voltage and the rover sees no satellites.
bool enableAntennaPower(HardwareSerial &ser) {
  return valsetU1(ser, 0x10A3002Eu, 0x01, "VALSET ANT-VOLTCTRL");
}

// CFG-CFG save of everything. NAKed or ignored on some HPG 1.51 builds, where
// an empty CFG-VALSET with the Flash layer is the documented replacement.
bool saveConfig(HardwareSerial &ser) {
  uint8_t p[13] = {};
  const uint32_t saveMask = 0x0000FFFFu;
  memcpy(&p[4], &saveMask, 4);
  p[12] = 0x17;  // BBR + Flash + EEPROM + SPI flash
  if (ubxCommand(ser, CLS_CFG, 0x09, p, sizeof(p), 1000, "CFG-CFG save") ==
      CMD_ACK)
    return true;

  const uint8_t vs[4] = {0x00, 0x04, 0x00, 0x00};  // layer Flash, no keys
  return ubxCommand(ser, CLS_CFG, 0x8A, vs, sizeof(vs), 1000,
                    "VALSET save") == CMD_ACK;
}

// NMEA sentences the phone side expects. GLL is not read by any GIS app here
// and only eats UART bandwidth, so it is turned off.
constexpr uint8_t kNmeaOn[] = {0x00,  // GGA
                               0x02,  // GSA
                               0x03,  // GSV
                               0x04,  // RMC
                               0x05,  // VTG
                               0x07,  // GST
                               0x08}; // ZDA
constexpr uint8_t kNmeaGll = 0x01;

}  // namespace

GnssInitStatus gnssInit(HardwareSerial &ser) {
  GnssInitStatus st{};
  st.result = GNSS_INIT_OK;

  DBG("\n[GNSS] ZED-F9P rover init (UBX)\n");

  // ---- 1. find the receiver -------------------------------------------------
  // u-blox units turn up at 38400 from the factory, at 115200 after an earlier
  // boot of this firmware, and at whatever u-center last wrote. Every standard
  // rate is tried and the byte count of each attempt is printed, so a silent
  // line, a wrong baud and a foreign protocol are told apart instead of guessed.
  //
  // The scan is repeated: the receiver boots its own firmware in a second or
  // two, and a single pass started too early finds a silent line and gives up
  // on a perfectly healthy unit.
  const uint32_t kRates[] = {GNSS_BAUD, 38400, 9600,  230400,
                             57600,     19200, 4800};
  uint32_t found = 0;
  for (uint8_t pass = 0; pass < 2 && !found; ++pass) {
    if (pass) delay(1200);  // let a receiver that is still booting come up
    for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); ++i) {
      ser.updateBaudRate(kRates[i]);
      delay(50);
      while (ser.available()) ser.read();
      // Three polls per rate: one lost frame must not condemn a rate.
      PingResult best{};
      uint8_t hits = 0;
      for (uint8_t t = 0; t < 3; ++t) {
        const PingResult one = ubxPing(ser, GNSS_UBX_PROBE_MS, false);
        if (one.answered) {
          best = one;
          ++hits;
        } else if (t == 0 && !best.bytes) {
          best = one;  // keep first result for logging
        }
      }
      if (hits) {
        found = kRates[i];
        break;
      }
      if (pass == 0 && best.bytes) {
        char text[sizeof(best.head) + 1];
        size_t n = 0;
        for (uint8_t k = 0; k < best.headLen; ++k) {
          const uint8_t b = best.head[k];
          text[n++] = (b >= 0x20 && b < 0x7F) ? (char)b : '.';
        }
        text[n] = '\0';
        DBG("[GNSS] %6lu baud: %u byte(s) \"%s\"\n", (unsigned long)kRates[i],
            (unsigned)best.bytes, text);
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
  ubxPing(ser, GNSS_UBX_PROBE_MS, true);  // say what firmware answered

  // ---- 2. move to GNSS_BAUD and set the protocol masks ----------------------
  // Always sent, even when the baud already matches: a unit touched by u-center
  // can sit at 115200 with the wrong protocol mask (this one had RTCM2 in and
  // NMEA out switched off), and the mask is what makes NMEA reach the phone.
  if (setBaud(ser, GNSS_BAUD)) {
    DBG("[GNSS] UART1 at %lu baud: UBX+RTCM3 in, UBX+NMEA out\n",
        (unsigned long)GNSS_BAUD);
  } else {
    ++st.rejected;
    DBG("[GNSS] UART1 could not be configured, staying at %lu\n",
        (unsigned long)found);
    ser.updateBaudRate(found);
    delay(50);
  }

  while (ser.available()) ser.read();
  ubxPing(ser, GNSS_UBX_PROBE_MS, true);
  // ---- 3. rover configuration ----------------------------------------------
  if (!setRate(ser, 1000)) ++st.rejected;  // 1 Hz
  if (!setDynModel(ser, GNSS_UBX_DYNMODEL)) ++st.rejected;

  for (size_t i = 0; i < sizeof(kNmeaOn); ++i)
    if (!setMsgRate(ser, 0xF0, kNmeaOn[i], 1)) ++st.rejected;
  if (!setMsgRate(ser, 0xF0, kNmeaGll, 0)) ++st.rejected;

#if USE_PPS
  if (!setTimePulse(ser)) ++st.rejected;
#endif

  // A unit left in base mode would never fix. HPG 1.50+ rejects the legacy
  // message, so fall back to the CFG-VALSET key that replaces it.
  if (!clearBaseModeLegacy(ser) && !clearBaseModeValset(ser)) {
    ++st.rejected;
    DBG("[GNSS] base-mode TMODE could not be cleared\n");
  }

  // Active antenna bias - without it the LNA is unpowered and no SV is seen.
  if (!enableAntennaPower(ser)) {
    ++st.rejected;
    DBG("[GNSS] antenna bias could not be enabled\n");
  }

  // Last: persist. Costs a flash write, the slowest answer in the sequence.
  if (!saveConfig(ser)) ++st.rejected;

  while (ser.available()) ser.read();  // drop the echo tail before bridging

  if (st.rejected) {
    st.result = GNSS_INIT_WARN;
    DBG("[GNSS] init done with %u rejected message(s)\n", st.rejected);
  } else {
    DBG("[GNSS] init done - F9P is a 1 Hz RTK rover at %lu baud\n",
        (unsigned long)GNSS_BAUD);
  }

  return st;
}

#endif  // GNSS_INIT_UBX
