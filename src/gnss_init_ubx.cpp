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

struct Frame {
  uint8_t cls;
  uint8_t id;
  uint8_t payload[128];
  uint8_t len;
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

// Reads one complete, checksum-verified UBX frame. Bytes that are not a frame
// (the NMEA stream, a partial one) are skipped.
bool ubxReadFrame(HardwareSerial &ser, uint32_t deadline, Frame &f) {
  uint8_t state = 0;  // 0 sync1, 1 sync2, 2 head, 3 payload, 4 ckA, 5 ckB
  uint8_t head[4];
  uint8_t hi = 0, pi = 0;
  uint8_t ckA = 0, ckB = 0;

  while ((int32_t)(millis() - deadline) < 0) {
    if (!ser.available()) {
      delay(1);
      continue;
    }
    const uint8_t c = (uint8_t)ser.read();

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
          if (len > sizeof(f.payload)) {  // not something we can hold
            state = 0;
            hi = 0;
            break;
          }
          f.len = (uint8_t)len;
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
    }
  }
  return false;
}

// Sends a message and waits for the ACK or NAK for exactly that class/id.
// Silence is a real outcome here, not a gap in the log: it is the only sign a
// dead or wrongly configured link gives.
CmdResult ubxCommand(HardwareSerial &ser, uint8_t cls, uint8_t id,
                     const uint8_t *payload, uint16_t len,
                     uint32_t waitMs = GNSS_UBX_WAIT_MS) {
  ubxSend(ser, cls, id, payload, len);

  Frame f;
  const uint32_t deadline = millis() + waitMs;
  while (ubxReadFrame(ser, deadline, f)) {
    if (f.cls != CLS_ACK || f.len < 2) continue;
    if (f.payload[0] != cls || f.payload[1] != id) continue;
    if (f.id == ID_ACK) return CMD_ACK;
    if (f.id == ID_NAK) return CMD_NAK;
  }
  return CMD_SILENT;
}

// MON-VER poll - proves the UART is alive and speaking UBX at this baud.
bool ubxPing(HardwareSerial &ser, uint32_t waitMs, bool verbose) {
  ubxSend(ser, CLS_MON, ID_MON_VER, nullptr, 0);

  Frame f;
  const uint32_t deadline = millis() + waitMs;
  while (ubxReadFrame(ser, deadline, f)) {
    if (f.cls != CLS_MON || f.id != ID_MON_VER) continue;

    if (verbose) {
      char sw[31];
      const size_t n = f.len < 30 ? f.len : 30;
      memcpy(sw, f.payload, n);
      sw[n] = '\0';
      DBG("[UBX] receiver firmware: %s\n", sw);
    }
    return true;
  }
  return false;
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
  // caller verifies by pinging at the new rate.
  ubxSend(ser, CLS_CFG, 0x00, (const uint8_t *)&p, sizeof(p));
  delay(200);
  while (ser.available()) ser.read();
  ser.updateBaudRate(baud);
  delay(100);
  return ubxPing(ser, GNSS_UBX_PROBE_MS, false);
}

bool setRate(HardwareSerial &ser, uint16_t periodMs) {
  const uint8_t p[6] = {(uint8_t)(periodMs & 0xFF), (uint8_t)(periodMs >> 8),
                        0x01, 0x00,   // navRate: 1 measurement per solution
                        0x01, 0x00};  // timeRef: GPS time
  return ubxCommand(ser, CLS_CFG, 0x08, p, sizeof(p)) == CMD_ACK;
}

// CFG-NAV5, mask bit 0 = apply dynModel only, every other field left alone.
bool setDynModel(HardwareSerial &ser, uint8_t dynModel) {
  uint8_t p[36] = {};
  p[0] = 0x01;
  p[2] = dynModel;
  return ubxCommand(ser, CLS_CFG, 0x24, p, sizeof(p)) == CMD_ACK;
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
  return ubxCommand(ser, CLS_CFG, 0x31, p, sizeof(p)) == CMD_ACK;
}
#endif

// CFG-VALSET: version 0, layers RAM|BBR|Flash, no transaction, then key+value.
// Used for settings whose classic message is rejected on HPG 1.50+.
bool valsetU1(HardwareSerial &ser, uint32_t key, uint8_t value,
              uint32_t waitMs = GNSS_UBX_WAIT_MS) {
  uint8_t p[9] = {0x00, 0x07, 0x00, 0x00};
  memcpy(&p[4], &key, 4);
  p[8] = value;
  return ubxCommand(ser, CLS_CFG, 0x8A, p, sizeof(p), waitMs) == CMD_ACK;
}

// CFG-TMODE3 with flags 0 = no base position, i.e. plain rover.
bool clearBaseModeLegacy(HardwareSerial &ser) {
  uint8_t p[20] = {};  // version 0, flags 0 = disabled
  return ubxCommand(ser, CLS_CFG, 0x71, p, sizeof(p)) == CMD_ACK;
}

// CFG-TMODE-MODE = 0 (disabled) through CFG-VALSET, the path HPG 1.50+ wants.
bool clearBaseModeValset(HardwareSerial &ser) {
  return valsetU1(ser, 0x20030001u, 0x00);
}

// CFG-HW-ANT-CFG-VOLTCTRL = 1: feed the active antenna's LNA. Without it the
// BT-800D gets no bias voltage and the rover sees no satellites.
bool enableAntennaPower(HardwareSerial &ser) {
  return valsetU1(ser, 0x10A3002Eu, 0x01);
}

// CFG-CFG save of everything. NAKed or ignored on some HPG 1.51 builds, where
// an empty CFG-VALSET with the Flash layer is the documented replacement.
bool saveConfig(HardwareSerial &ser) {
  uint8_t p[13] = {};
  const uint32_t saveMask = 0x0000FFFFu;
  memcpy(&p[4], &saveMask, 4);
  p[12] = 0x17;  // BBR + Flash + EEPROM + SPI flash
  if (ubxCommand(ser, CLS_CFG, 0x09, p, sizeof(p), 1000) == CMD_ACK) return true;

  const uint8_t vs[4] = {0x00, 0x04, 0x00, 0x00};  // layer Flash, no keys
  return ubxCommand(ser, CLS_CFG, 0x8A, vs, sizeof(vs), 1000) == CMD_ACK;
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
  // Factory default is 38400; a unit configured by an earlier boot of this
  // firmware is already at GNSS_BAUD. Target rate first, so our own rover costs
  // no probing.
  const uint32_t kRates[] = {GNSS_BAUD, 38400, 9600};
  uint32_t found = 0;
  for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); ++i) {
    ser.updateBaudRate(kRates[i]);
    delay(50);
    while (ser.available()) ser.read();
    if (ubxPing(ser, GNSS_UBX_PROBE_MS, false)) {
      found = kRates[i];
      break;
    }
  }

  if (!found) {
    st.result = GNSS_INIT_NO_REPLY;
    st.noReply = 1;
    DBG("[GNSS] NO REPLY - no UBX answer at %lu/38400/9600, init aborted\n",
        (unsigned long)GNSS_BAUD);
    return st;
  }
  DBG("[GNSS] receiver answered at %lu baud\n", (unsigned long)found);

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
