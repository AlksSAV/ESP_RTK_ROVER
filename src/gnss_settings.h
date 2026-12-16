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
  uint8_t rateHz;      // navigation / NMEA rate: one of 1, 2, 5, 10
};

// The rates every supported receiver can be asked for, ascending. A 1 Hz rover
// is enough to stand on a point; a pole walked with, or a rover on a vehicle,
// needs the solution and the NMEA output to keep up with it.
constexpr uint8_t kGnssRates[] = {1, 2, 5, 10};

// Snap anything to the nearest supported rate, so a half-typed value or a
// setting written by an older firmware never reaches a receiver.
uint8_t gnssRateSanitize(uint8_t rateHz);

// The rate as each family spells it. ComNav wants the log period in seconds
// ("ONTIME 0.2"), Unicore the same number as its NMEA rate, u-blox the
// measurement period in milliseconds and the message rate in solutions per
// second.
const char *gnssRatePeriod(uint8_t rateHz);   // "1" / "0.5" / "0.2" / "0.1"
uint16_t gnssRateMeasureMs(uint8_t rateHz);  // 1000 / 500 / 200 / 100
uint8_t gnssRatePerSec(uint8_t rateHz);      // 1 / 2 / 5 / 10

// Expand a receiver command template. `{port}` is the receiver port, `{rate}`
// the rate in hertz, `{period}` the same rate as a log period in seconds.
//
// Deliberately not printf: a command template that names both a port and a
// rate has to fill two placeholders, and the argument order of a %-format is
// the kind of mistake that compiles clean and configures the wrong port.
void gnssFormatCmd(char *out, size_t outLen, const char *fmt,
                   const char *port, uint8_t rateHz);

// Fills *out with the stored settings, or with the config.h defaults when NVS
// has nothing yet.
void gnssLoadSettings(GnssSettings *out);

// Stores *s and reports what was kept, for the boot log.
void gnssSaveSettings(const GnssSettings *s);

// "auto" / "ComNav" / "u-blox" / "Unicore" for the boot log and the dashboard.
const char *gnssProtoName(uint8_t proto);