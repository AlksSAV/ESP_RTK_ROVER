// u-blox high-precision receiver - configure as an RTK rover over the same UART
// the bridge then uses. UBX counterpart of gnss_init.cpp (ComNav K803 ASCII).
//
// Two generations of firmware are supported by this one file, and the choice is
// made at run time by probing, not by a build flag:
//
//   * ZED-F9P, HPG 1.51 (PROTVER 27.50) - classic CFG-PRT / CFG-RATE / CFG-NAV5
//     / CFG-MSG / CFG-TP5 / CFG-TMODE3 messages. They are marked deprecated
//     there but still accepted, and unlike CFG-VALSET one unsupported key
//     cannot take a whole batch down.
//   * ZED-X20P, HPG 2.10 (PROTVER 50.11) - the classic messages are GONE
//     (interface description 3.10 lists only CFG-CFG/OTP/RST/VALDEL/VALGET/
//     VALSET), so every setting has to go through the CFG-VALSET key database.
//
// What the sequence does, on either generation:
//   * finds the receiver's current baud,
//   * moves UART1 to the configured baud: UBX + RTCM3 in, UBX + NMEA out,
//   * navigation rate from NVS (1/2/5/10 Hz), dynamic model for a carried pole,
//   * NMEA GGA/GSA/RMC/VTG at that rate, GSV once every 5 s, GST/ZDA at 1 Hz,
//     GLL off,
//   * 1 PPS on the time pulse output (USE_PPS),
//   * clears a leftover base-station mode, so the unit is a rover again,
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
#define DBG(...)                  \
  do {                            \
    if (!usbNmeaMuted())          \
      Serial.printf(__VA_ARGS__); \
  } while (0)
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

// CFG-PRT payload (20 bytes). Only the classic firmware has this message.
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
  char swVersion[31];  // MON-VER software version, NUL-terminated
  char protVer[16];    // PROTVER extension value, "" when not reported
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

// MON-VER poll - proves the UART is alive and speaking UBX at this baud, and
// carries the two strings the boot log wants: the software version and, when
// the firmware reports it, PROTVER. The version is printed, never used to pick
// a configuration path - a capability probe does that (legacyCfgSupported).
PingResult ubxPing(HardwareSerial &ser, uint32_t waitMs, bool verbose) {
  ubxSend(ser, CLS_MON, ID_MON_VER, nullptr, 0);

  PingResult r{};
  Frame f;
  const uint32_t deadline = millis() + waitMs;
  while (ubxReadFrame(ser, deadline, f, &r)) {
    if (f.cls != CLS_MON || f.id != ID_MON_VER) continue;

    // swVersion is a 30-byte field that may not be NUL-terminated inside the
    // frame, so it is copied into a 31-byte buffer and terminated here.
    const size_t n = f.len < 30 ? f.len : 30;
    memcpy(r.swVersion, f.payload, n);
    r.swVersion[n] = '\0';

    // Extension strings are 30-byte records after the 40-byte fixed header.
    // "PROTVER 50.11" is the one that tells the generations apart in the log.
    for (uint16_t off = 40; off < f.len; off += 30) {
      const uint16_t avail = (uint16_t)(f.len - off);
      char ext[31];
      const uint16_t m = avail < 30 ? avail : 30;
      memcpy(ext, f.payload + off, m);
      ext[m] = '\0';
      if (strncmp(ext, "PROTVER ", 8) == 0) {
        strncpy(r.protVer, ext + 8, sizeof(r.protVer) - 1);
        r.protVer[sizeof(r.protVer) - 1] = '\0';
        break;
      }
    }

    if (verbose) DBG("[UBX] receiver firmware: %s\n", r.swVersion);
    r.answered = true;
    break;
  }
  return r;
}

// ---- classic configuration messages (HPG 1.x: F9P) -------------------------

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
// rateSPI, reserved. The 3-byte port-mask form is NAKed by F9P. rateUART1 is
// the number of navigation epochs between messages, or 0 to disable output.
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
//
// What rate each sentence is asked for:
//   NMEA_FOLLOW - the configured navigation rate (the position and motion a
//                 GIS app plots while the rover moves)
//   NMEA_1HZ    - 1 Hz whatever the navigation rate is (GST, ZDA)
//   NMEA_GSV    - once every kGsvPeriodSec seconds: the largest frame the
//                 receiver emits, duplicated per constellation, and it only
//                 feeds the satellite list
enum NmeaRate : uint8_t { NMEA_FOLLOW, NMEA_1HZ, NMEA_GSV };

struct NmeaMsg {
  uint8_t id;
  NmeaRate rate;
};
constexpr NmeaMsg kNmeaOn[] = {
    {0x00, NMEA_FOLLOW},  // GGA
    {0x02, NMEA_FOLLOW},  // GSA
    {0x03, NMEA_GSV},     // GSV
    {0x04, NMEA_FOLLOW},  // RMC
    {0x05, NMEA_FOLLOW},  // VTG
    {0x07, NMEA_1HZ},     // GST
    {0x08, NMEA_1HZ},     // ZDA
};
constexpr uint8_t kNmeaGll = 0x01;

// CFG-MSG / CFG-MSGOUT count navigation epochs between outputs.
uint8_t nmeaRateValue(NmeaRate kind, uint8_t rateHz) {
  switch (kind) {
    case NMEA_FOLLOW:
      return 1;       // every navigation epoch
    case NMEA_GSV:
      return gnssGsvEpochs(rateHz);
    default:
      return rateHz;  // once per second
  }
}

// ---- configuration by key (HPG 2.x: X20P) ----------------------------------
//
// HPG 2.10 keeps only the key database: CFG-PRT/RATE/NAV5/MSG/TP5/TMODE3 do
// not exist any more (interface description 3.10). Everything below is one
// CFG-VALSET per group, with the same intent as the classic sequence above.
// Keys verified against the ZED-X20P HPG 2.10 interface description (6.9.x).

// Value width is encoded in the key itself (bits 30..28): 0x1 one bit stored in
// a byte, 0x2 one byte, 0x3 two bytes, 0x4 four bytes, 0x5 eight bytes. Reading
// it from the key keeps one builder for every item instead of a hand-written
// payload per message, where a wrong width would silently corrupt the batch.
uint8_t keySize(uint32_t key) {
  switch ((key >> 28) & 0x7) {
    case 0x1:
    case 0x2:
      return 1;
    case 0x3:
      return 2;
    case 0x4:
      return 4;
    case 0x5:
      return 8;
    default:
      return 0;  // invalid key - the caller must not build a frame from it
  }
}

struct KV {
  uint32_t key;
  uint64_t val;
};

constexpr uint8_t kLayerRam = 0x01;
constexpr uint8_t kLayerBbr = 0x02;
constexpr uint8_t kLayerFlash = 0x04;
constexpr uint8_t kLayersAll = kLayerRam | kLayerBbr | kLayerFlash;

// CFG-VALSET v0: version, layers, two reserved bytes, then key/value pairs with
// no padding - the value is written at its natural width straight after the
// 4-byte key. Little-endian host matches the little-endian wire format.
CmdResult valsetBatch(HardwareSerial &ser, uint8_t layers, const KV *kv,
                      size_t n, const char *name, uint32_t waitMs) {
  uint8_t p[4 + 24 * 12];
  size_t len = 4;
  p[0] = 0x00;  // version
  p[1] = layers;
  p[2] = 0x00;
  p[3] = 0x00;
  for (size_t i = 0; i < n; ++i) {
    const uint8_t sz = keySize(kv[i].key);
    if (!sz || len + 4 + sz > sizeof(p)) return CMD_NAK;
    memcpy(&p[len], &kv[i].key, 4);
    len += 4;
    uint64_t v = kv[i].val;
    memcpy(&p[len], &v, sz);
    len += sz;
  }
  return ubxCommand(ser, CLS_CFG, 0x8A, p, (uint16_t)len, waitMs, name);
}

// A batch is one ACK/NAK for all keys. When it is NAKed the batch is replayed
// one key at a time, so the log names the offending item instead of hiding it
// behind a single rejection - CFG-VALSET is non-transactional, the accepted
// keys of the failed batch stay applied either way.
bool valsetKeys(HardwareSerial &ser, uint8_t layers, const KV *kv, size_t n,
                const char *name) {
  if (valsetBatch(ser, layers, kv, n, name, GNSS_UBX_WAIT_MS) == CMD_ACK)
    return true;
  bool all = true;
  for (size_t i = 0; i < n; ++i) {
    char one[40];
    snprintf(one, sizeof(one), "%s[%u]", name, (unsigned)i);
    if (valsetBatch(ser, layers, &kv[i], 1, one, GNSS_UBX_WAIT_MS) != CMD_ACK)
      all = false;
  }
  return all;
}

// CFG-UART1 (6.9.28), CFG-UART1INPROT (6.9.29), CFG-UART1OUTPROT (6.9.30).
constexpr uint32_t K_UART1_BAUDRATE = 0x40520001;
constexpr uint32_t K_UART1IN_UBX = 0x10730001;
constexpr uint32_t K_UART1IN_RTCM3X = 0x10730004;
constexpr uint32_t K_UART1OUT_UBX = 0x10740001;
constexpr uint32_t K_UART1OUT_NMEA = 0x10740002;

// CFG-RATE (6.9.16), CFG-NAVSPG (6.9.13), CFG-TMODE (6.9.25), CFG-HW (6.9.4).
constexpr uint32_t K_RATE_MEAS = 0x30210001;    // U2, 0.001 s
constexpr uint32_t K_RATE_NAV = 0x30210002;     // U2, measurements per solution
constexpr uint32_t K_RATE_TIMEREF = 0x20210003; // E1, 1 = GPS
constexpr uint32_t K_NAVSPG_DYNMODEL = 0x20110021;
constexpr uint32_t K_TMODE_MODE = 0x20030001;    // E1, 0 = disabled
constexpr uint32_t K_HW_ANT_VOLTCTRL = 0x10a3002e;

// UBX-NAV-PVT on UART1: the receiver's own solution verdict (fixType,
// carrSoln, satellites, accuracy) for the dashboard. X20 HPG 2.10 key
// CFG-MSGOUT-UBX_NAV_PVT_UART1 (interface description 6.9.10).
constexpr uint32_t K_MSGOUT_NAV_PVT_UART1 = 0x20910007;

// CFG-MSGOUT NMEA on UART1 (6.9.10). Order matches kNmeaOn below, with GLL
// appended last so the same table both enables and disables.
constexpr uint32_t kNmeaKeysUart1[] = {
    0x209100bb,  // GGA
    0x209100c0,  // GSA
    0x209100c5,  // GSV
    0x209100ac,  // RMC
    0x209100b1,  // VTG
    0x209100d4,  // GST
    0x209100d9,  // ZDA
    0x209100ca,  // GLL - kept off
};
// The rate each of those keys is asked for, in the same order: GGA/GSA/RMC/VTG
// follow the navigation rate, GSV once every kGsvPeriodSec seconds, GST/ZDA at
// 1 Hz, and GLL off.
constexpr NmeaRate kNmeaKind[] = {NMEA_FOLLOW, NMEA_FOLLOW, NMEA_GSV,
                                  NMEA_FOLLOW, NMEA_FOLLOW, NMEA_1HZ,
                                  NMEA_1HZ,    NMEA_1HZ};

// CFG-TP (6.9.26). X20P exposes TP2 keys only - there is no TP1 in HPG 2.10.
#if USE_PPS
constexpr uint32_t K_TP_PULSE_DEF = 0x20050023;        // E1, 1 = FREQ
constexpr uint32_t K_TP_PULSE_LENGTH_DEF = 0x20050030; // E1, 1 = LENGTH (us)
constexpr uint32_t K_TP_FREQ_TP2 = 0x40050026;
constexpr uint32_t K_TP_FREQ_LOCK_TP2 = 0x40050027;
constexpr uint32_t K_TP_LEN_TP2 = 0x4005000f;
constexpr uint32_t K_TP_LEN_LOCK_TP2 = 0x40050010;
constexpr uint32_t K_TP_TP2_ENA = 0x10050012;
constexpr uint32_t K_TP_SYNC_GNSS_TP2 = 0x10050013;
constexpr uint32_t K_TP_USE_LOCKED_TP2 = 0x10050014;
constexpr uint32_t K_TP_ALIGN_TOW_TP2 = 0x10050015;
constexpr uint32_t K_TP_POL_TP2 = 0x10050016;  // 1 = rising edge at top of sec
#endif

// X20P equivalent of setBaud(): the port, its baud rate and both protocol
// masks are one key batch. As with CFG-PRT the receiver may switch before it
// can answer, so the new rate is verified by pinging there, not by the ACK.
bool setBaudValset(HardwareSerial &ser, uint32_t baud) {
  const KV kv[] = {
      {K_UART1_BAUDRATE, baud},
      {K_UART1IN_UBX, 1},
      {K_UART1IN_RTCM3X, 1},
      {K_UART1OUT_UBX, 1},
      {K_UART1OUT_NMEA, 1},
  };
  valsetBatch(ser, kLayersAll, kv, sizeof(kv) / sizeof(kv[0]), "VALSET UART1",
              500);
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

// The configured rate, GPS time base, dynamic model for a carried pole, and
// UBX-NAV-PVT on UART1 so the dashboard gets the engine's own verdict.
bool setRateDynValset(HardwareSerial &ser, uint8_t rateHz) {
  const KV kv[] = {
      {K_RATE_MEAS, gnssRateMeasureMs(rateHz)},
      {K_RATE_NAV, 1},
      {K_RATE_TIMEREF, 1},  // GPS
      {K_NAVSPG_DYNMODEL, GNSS_UBX_DYNMODEL},
      {K_MSGOUT_NAV_PVT_UART1, 1},
  };
  return valsetKeys(ser, kLayersAll, kv, sizeof(kv) / sizeof(kv[0]),
                    "VALSET RATE/NAV");
}

// One batch sets all eight NMEA rates: the seven the phone needs, each at its
// own kind (see kNmeaKind), and GLL to 0, which also clears a GLL left on by
// an earlier configuration.
bool setNmeaValset(HardwareSerial &ser, uint8_t rateHz) {
  const size_t n = sizeof(kNmeaKeysUart1) / sizeof(kNmeaKeysUart1[0]);
  KV kv[8];
  for (size_t i = 0; i < n; ++i) {
    kv[i].key = kNmeaKeysUart1[i];
    kv[i].val = (i + 1 == n) ? 0 : nmeaRateValue(kNmeaKind[i], rateHz);
  }
  return valsetKeys(ser, kLayersAll, kv, n, "VALSET NMEA");
}

// Plain rover (no base position) and the active antenna's LNA bias.
bool setModeAntValset(HardwareSerial &ser) {
  const KV kv[] = {
      {K_TMODE_MODE, 0},
      {K_HW_ANT_VOLTCTRL, 1},
  };
  return valsetKeys(ser, kLayersAll, kv, sizeof(kv) / sizeof(kv[0]),
                    "VALSET TMODE/ANT");
}

#if USE_PPS
// 1 Hz, 100 ms high, rising edge, locked to GNSS time - the same pulse the
// classic CFG-TP5 path asks for, expressed as TP2 keys.
bool setTimePulseValset(HardwareSerial &ser) {
  const KV kv[] = {
      {K_TP_PULSE_DEF, 1},         // FREQ
      {K_TP_FREQ_TP2, 1},          // 1 Hz
      {K_TP_FREQ_LOCK_TP2, 1},
      {K_TP_PULSE_LENGTH_DEF, 1},  // LENGTH in us
      {K_TP_LEN_TP2, 100000},      // 100 ms high
      {K_TP_LEN_LOCK_TP2, 100000},
      {K_TP_TP2_ENA, 1},
      {K_TP_SYNC_GNSS_TP2, 1},
      {K_TP_USE_LOCKED_TP2, 1},
      {K_TP_ALIGN_TOW_TP2, 1},
      {K_TP_POL_TP2, 1},           // rising edge at top of second
  };
  return valsetKeys(ser, kLayersAll, kv, sizeof(kv) / sizeof(kv[0]),
                    "VALSET TP2");
}
#endif

// Empty CFG-VALSET with the Flash layer is how HPG 2.x persists the database.
bool saveValset(HardwareSerial &ser) {
  const uint8_t p[4] = {0x00, kLayerFlash, 0x00, 0x00};  // no keys = save
  return ubxCommand(ser, CLS_CFG, 0x8A, p, sizeof(p), 1000, "VALSET save") ==
         CMD_ACK;
}

// Which configuration interface does this firmware expose?
//
// The probe has to be a *set*, not a poll: a CFG-MSG poll is answered with a
// CFG-MSG frame, which is neither ACK nor NAK, so it would look like silence on
// every receiver. Setting GLL to 0 Hz is the smallest harmless set - the
// classic path turns GLL off later anyway, and on HPG 2.x the message does not
// exist, so the NAK (or the silence of a receiver that drops unknown messages)
// leaves the configuration untouched.
//
// The answer picks the path; the version strings are logged but never trusted,
// so a future firmware is classified by what it does, not by a number.
bool legacyCfgSupported(HardwareSerial &ser) {
  const uint8_t gllOff[8] = {0xF0, kNmeaGll, 0, 0, 0, 0, 0, 0};
  return ubxCommand(ser, CLS_CFG, 0x01, gllOff, sizeof(gllOff), 400,
                    "probe CFG-MSG") == CMD_ACK;
}

}  // namespace

// One-shot probe for the boot dispatcher: a valid, checksum-verified MON-VER
// answer at the baud currently set on the UART means a u-blox receiver.
bool gnssProbeUbx(HardwareSerial &ser, uint32_t waitMs) {
  return ubxPing(ser, waitMs, false).answered;
}

GnssInitStatus gnssInitUbx(HardwareSerial &ser, const GnssSettings &cfg,
                           uint32_t foundBaud) {
  GnssInitStatus st{};
  st.result = GNSS_INIT_OK;
  st.proto = GNSS_PROTO_UBX;

  const uint32_t targetBaud = cfg.baud;
  const uint8_t rateHz = gnssRateSanitize(cfg.rateHz);
  DBG("\n[GNSS] u-blox rover init (UBX) at %u Hz\n", (unsigned)rateHz);

  // ---- 1. find the receiver -------------------------------------------------
  // u-blox units turn up at 38400 from the factory, at 115200 after an earlier
  // boot of this firmware, and at whatever u-center last wrote. Every standard
  // rate is tried and the byte count of each attempt is printed, so a silent
  // line, a wrong baud and a foreign protocol are told apart instead of guessed.
  //
  // The scan is repeated: the receiver boots its own firmware in a second or
  // two, and a single pass started too early finds a silent line and gives up
  // on a perfectly healthy unit. When the dispatcher already found the baud,
  // that probe is reused.
  uint32_t found = foundBaud;
  if (found) {
    ser.updateBaudRate(found);
    delay(50);
    while (ser.available()) ser.read();
  } else {
    const uint32_t kRates[] = {targetBaud, 115200, 38400, 9600,  230400,
                               57600,     19200,  4800};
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
  }

  if (!found) {
    st.result = GNSS_INIT_NO_REPLY;
    st.noReply = 1;
    DBG("[GNSS] NO REPLY - nothing on UART1 at any standard rate, init "
        "aborted\n");
    return st;
  }
  DBG("[GNSS] receiver answered at %lu baud\n", (unsigned long)found);
  const PingResult ver = ubxPing(ser, GNSS_UBX_PROBE_MS, true);
  strlcpy(st.model, ver.swVersion[0] ? ver.swVersion : "u-blox",
          sizeof(st.model));

  // ---- 2. which configuration interface does this firmware expose? ----------
  const bool legacy = legacyCfgSupported(ser);
  DBG("[GNSS] config path: %s (fw %s, PROTVER %s)\n",
      legacy ? "classic CFG-*" : "CFG-VALSET keys",
      ver.swVersion[0] ? ver.swVersion : "?",
      ver.protVer[0] ? ver.protVer : "?");
  while (ser.available()) ser.read();

  if (legacy) {
    // ---- 3. move to the configured baud and set the protocol masks ---------
    // Always sent, even when the baud already matches: a unit touched by
    // u-center can sit at 115200 with the wrong protocol mask (this one had
    // RTCM2 in and NMEA out switched off), and the mask is what makes NMEA
    // reach the phone.
    if (setBaud(ser, targetBaud)) {
      found = targetBaud;
      DBG("[GNSS] UART1 at %lu baud: UBX+RTCM3 in, UBX+NMEA out\n",
          (unsigned long)targetBaud);
    } else {
      ++st.rejected;
      DBG("[GNSS] UART1 could not be configured, staying at %lu\n",
          (unsigned long)found);
      ser.updateBaudRate(found);
      delay(50);
    }

    while (ser.available()) ser.read();
    ubxPing(ser, GNSS_UBX_PROBE_MS, true);

    // ---- 4. rover configuration --------------------------------------------
    if (!setRate(ser, gnssRateMeasureMs(rateHz))) ++st.rejected;
    if (!setDynModel(ser, GNSS_UBX_DYNMODEL)) ++st.rejected;

    // UBX-NAV-PVT (class 0x01, id 0x07) every navigation epoch: the receiver's
    // own solution quality (fixType, carrSoln, satellites, accuracy) for the
    // dashboard. NMEA GGA stays for the phone apps.
    if (!setMsgRate(ser, 0x01, 0x07, 1)) ++st.rejected;

    const size_t nOn = sizeof(kNmeaOn) / sizeof(kNmeaOn[0]);
    for (size_t i = 0; i < nOn; ++i)
      if (!setMsgRate(ser, 0xF0, kNmeaOn[i].id,
                      nmeaRateValue(kNmeaOn[i].rate, rateHz)))
        ++st.rejected;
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
  } else {
    // ---- 3. same configuration, expressed as CFG-VALSET keys --------------
    if (setBaudValset(ser, targetBaud)) {
      found = targetBaud;
      DBG("[GNSS] UART1 at %lu baud: UBX+RTCM3 in, UBX+NMEA out\n",
          (unsigned long)targetBaud);
    } else {
      ++st.rejected;
      DBG("[GNSS] UART1 could not be configured, staying at %lu\n",
          (unsigned long)found);
      ser.updateBaudRate(found);
      delay(50);
    }

    while (ser.available()) ser.read();
    ubxPing(ser, GNSS_UBX_PROBE_MS, true);

    // ---- 4. rover configuration --------------------------------------------
    if (!setRateDynValset(ser, rateHz)) ++st.rejected;
    if (!setNmeaValset(ser, rateHz)) ++st.rejected;
#if USE_PPS
    if (!setTimePulseValset(ser)) ++st.rejected;
#endif
    if (!setModeAntValset(ser)) ++st.rejected;

    // Last: persist to flash.
    if (!saveValset(ser)) ++st.rejected;
  }

  while (ser.available()) ser.read();  // drop the echo tail before bridging

  st.baud = found;
  if (st.rejected) {
    st.result = GNSS_INIT_WARN;
    DBG("[GNSS] init done with %u rejected message(s)\n", st.rejected);
  } else {
    DBG("[GNSS] init done - u-blox is a %u Hz RTK rover at %lu baud\n",
        (unsigned)rateHz, (unsigned long)st.baud);
  }

  return st;
}

#endif  // GNSS_INIT_UBX
