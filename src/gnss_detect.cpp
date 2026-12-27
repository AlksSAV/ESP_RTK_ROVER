// Boot dispatcher: find out which receiver is attached and configure it.
//
// One image covers every supported receiver. At boot the UART is scanned at the
// standard rates and each protocol is probed for on every rate; the first one
// that answers wins and its initializer takes over. The NVS settings can force
// a protocol, a target baud and a receiver port, so a board that has been moved
// between receivers needs no rebuild.
//
//   ComNav K803   ASCII: INTERFACEMODE / LOG / SAVECONFIG
//   u-blox F9P/X20P UBX: MON-VER, CFG-* or CFG-VALSET
//   Unicore UM980/UM982 ASCII: VERSION, CONFIG, MODE, SAVECONFIG

#include <Arduino.h>

#include "config.h"
#include "gnss_init.h"
#include "gnss_settings.h"

#if DEBUG_USB
#define DBG(...)                  \
  do {                            \
    if (!usbNmeaMuted())          \
      Serial.printf(__VA_ARGS__); \
  } while (0)
#else
#define DBG(...) ((void)0)
#endif

#if GNSS_INIT_K803 || GNSS_INIT_UBX || GNSS_INIT_UM980

namespace {

// Rates a receiver may be found at, target baud first (see gnssInit). The high
// end covers what a Unicore may be left at by UPrecise: manual V2 EN R1.16
// Table 4-3 lists 460800 and 921600 as valid, and a unit saved at either is
// invisible to a scan that stops at 230400 - a real UM982 was found sitting at
// 460800 and answered nothing below it. 115200 is the factory default of a
// Unicore UM960 and must be in the list, or a fresh unit is never found.
static const uint32_t kRates[] = {GNSS_BAUD, 115200, 38400, 9600, 230400,
                                  57600,     19200,  4800,  460800, 921600};

}  // namespace

GnssInitStatus gnssInit(HardwareSerial &ser) {
  GnssInitStatus st{};
  st.result = GNSS_INIT_OK;

  GnssSettings cfg;
  gnssLoadSettings(&cfg);

  uint32_t rates[sizeof(kRates) / sizeof(kRates[0]) + 1];
  size_t nRates = 0;
  rates[nRates++] = cfg.baud;
  for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); ++i)
    if (kRates[i] != cfg.baud) rates[nRates++] = kRates[i];

  DBG("\n[GNSS] rover init: protocol=%s, target baud=%lu, port=%s\n",
      gnssProtoName(cfg.proto), (unsigned long)cfg.baud,
      cfg.port[0] ? cfg.port : "default");

  // The receiver boots its own firmware in a second or two, so a scan started
  // too early can find a silent line. Repeat once after a pause.
  uint32_t foundBaud = 0;
  uint8_t foundProto = GNSS_PROTO_AUTO;
  for (uint8_t pass = 0; pass < 2 && !foundProto; ++pass) {
    if (pass) delay(1200);
    for (size_t i = 0; i < nRates && !foundProto; ++i) {
      const uint32_t rate = rates[i];
      ser.updateBaudRate(rate);
      delay(50);
      while (ser.available()) ser.read();

      // u-blox first: a UBX frame is the only answer that cannot be confused
      // with the other two, and a receiver already configured by this firmware
      // sits at the target baud.
#if GNSS_INIT_UBX
      if (cfg.proto == GNSS_PROTO_AUTO || cfg.proto == GNSS_PROTO_UBX) {
        if (gnssProbeUbx(ser, GNSS_DETECT_PROBE_MS)) {
          foundProto = GNSS_PROTO_UBX;
          foundBaud = rate;
          break;
        }
        while (ser.available()) ser.read();
      }
#endif
#if GNSS_INIT_UM980
      if (cfg.proto == GNSS_PROTO_AUTO || cfg.proto == GNSS_PROTO_UNICORE) {
        if (gnssProbeUnicore(ser, GNSS_DETECT_PROBE_MS)) {
          foundProto = GNSS_PROTO_UNICORE;
          foundBaud = rate;
          break;
        }
        while (ser.available()) ser.read();
      }
#endif
#if GNSS_INIT_K803
      if (cfg.proto == GNSS_PROTO_AUTO || cfg.proto == GNSS_PROTO_COMNAV) {
        if (gnssProbeComNav(ser, GNSS_DETECT_PROBE_MS)) {
          foundProto = GNSS_PROTO_COMNAV;
          foundBaud = rate;
          break;
        }
        while (ser.available()) ser.read();
      }
#endif
    }
  }

  if (!foundProto) {
    st.result = GNSS_INIT_NO_REPLY;
    st.noReply = 1;
    // Put the UART back on the configured baud instead of leaving it at the
    // last rate the scan tried (usually 4800): a receiver that boots late
    // starts streaming at its own configured rate, and the bridge must be
    // listening there to read that stream.
    ser.updateBaudRate(cfg.baud);
    st.baud = cfg.baud;
    DBG("[GNSS] NO REPLY - no receiver answered on UART at any standard "
        "rate, UART returned to %lu baud\n", (unsigned long)cfg.baud);
    return st;
  }

  DBG("[GNSS] detected %s at %lu baud\n", gnssProtoName(foundProto),
      (unsigned long)foundBaud);

  switch (foundProto) {
#if GNSS_INIT_K803
    case GNSS_PROTO_COMNAV:
      return gnssInitComNav(ser, cfg, foundBaud);
#endif
#if GNSS_INIT_UBX
    case GNSS_PROTO_UBX:
      return gnssInitUbx(ser, cfg, foundBaud);
#endif
#if GNSS_INIT_UM980
    case GNSS_PROTO_UNICORE:
      return gnssInitUnicore(ser, cfg, foundBaud);
#endif
    default:
      break;
  }

  st.result = GNSS_INIT_NO_REPLY;
  return st;
}

#else  // every protocol compiled out - the receiver is taken as configured

GnssInitStatus gnssInit(HardwareSerial &) { return {GNSS_INIT_SKIPPED, 0, 0}; }

#endif  // GNSS_INIT_K803 || GNSS_INIT_UBX || GNSS_INIT_UM980