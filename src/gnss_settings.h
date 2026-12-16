#pragma once

// Receiver settings that survive a reflash: which protocol to speak, which
// baud the UART runs at, which receiver port the commands name, the UM982
// baseline length, and the pole length for UM982 tilt compensation. They live
// in NVS and are edited from the dashboard, so a receiver can be moved to
// another port or another baud without a rebuild.

#include <stdint.h>

#include "config.h"

// What the ESP32 says to the receiver. AUTO probes the UART at boot and picks
// the protocol that answers; the others force one.
enum GnssProto : uint8_t {
  GNSS_PROTO_AUTO = 0,
  GNSS_PROTO_COMNAV = 1,  // ComNav K803, ASCII
  GNSS_PROTO_UBX = 2,     // u-blox F9P / X20P
  GNSS_PROTO_UNICORE = 3, // Unicore UM980 / UM982, ASCII
};

struct GnssSettings {
  uint8_t proto;      // GnssProto
  uint32_t baud;      // baud the receiver is configured to
  char port[8];       // "COM1".."COM3"; empty = the family default
  uint16_t baselineCm;  // UM982 antenna baseline, 0 = receiver measures it
  uint16_t poleLenCm;   // UM982 pole length for tilt compensation, 0 = off
};

// Fills *out with the stored settings, or with the config.h defaults when NVS
// has nothing yet.
void gnssLoadSettings(GnssSettings *out);

// Stores *s and reports what was kept, for the boot log.
void gnssSaveSettings(const GnssSettings *s);

// "auto" / "ComNav" / "u-blox" / "Unicore" for the boot log and the dashboard.
const char *gnssProtoName(uint8_t proto);