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
  // Aim target: one point saved from the dashboard's Aim tab. Stored as
  // integers so the flash keeps the digits the user typed (1e-7 deg, mm).
  bool aimValid;       // a target point has been saved
  int32_t aimLatE7;    // target latitude, degrees * 1e7
  int32_t aimLonE7;    // target longitude, degrees * 1e7
  int32_t aimHaeMm;    // target ellipsoidal height, millimetres
};

// The rates every supported receiver can be asked for, ascending. A 1 Hz rover
// is enough to stand on a point; a pole walked with, or a rover on a vehicle,
// needs the solution and the NMEA output to keep up with it.
constexpr uint8_t kGnssRates[] = {1, 2, 5, 10};

// Snap anything to the nearest supported rate, so a half-typed value or a
// setting written by an older firmware never reaches a receiver.
uint8_t gnssRateSanitize(uint8_t rateHz);

// ComNav and Unicore use the log period in seconds; u-blox CFG-RATE uses the
// measurement period in milliseconds.
const char *gnssRatePeriod(uint8_t rateHz);   // "1" / "0.5" / "0.2" / "0.1"
uint16_t gnssRateMeasureMs(uint8_t rateHz);  // 1000 / 500 / 200 / 100

// GSV is the largest frame a receiver emits and it is duplicated per
// constellation, yet the dashboard only reads it for the satellite list - so
// it is asked for once every 5 seconds (0.2 Hz) instead of at the navigation
// rate. ComNav and Unicore spell that as a period in seconds ("{slow}"); a
// u-blox CFG-MSG / CFG-MSGOUT rate is a count of navigation epochs between
// outputs, so 0.2 Hz is kGsvPeriodSec * rateHz epochs.
constexpr uint8_t kGsvPeriodSec = 5;
uint8_t gnssGsvEpochs(uint8_t rateHz);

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

// ---------------------------------------------------------------------------
// USB NMEA output
// ---------------------------------------------------------------------------
// The XIAO's USB-C port is a USB-Serial-JTAG controller: the PC sees it as a
// COM port, and with ARDUINO_USB_CDC_ON_BOOT it carries the debug console.
// When usbNmea is on, the console goes quiet and the same port streams the
// receiver's NMEA uplink instead - so u-center, QGIS or any other NMEA reader
// on the PC gets a clean COM port with nothing but sentences.
//
// One port, one owner: the flag is stored in its own NVS namespace and applied
// at boot, because the console has to be released before the first sentence is
// written. The dashboard toggles it over /api/usb_nmea.
void usbNmeaLoad(bool *out);
void usbNmeaSave(bool on);

// True once usbNmeaLoad() has seen the flag set. Every translation unit's DBG()
// checks this: a debug line written into the port while it carries NMEA would
// land in the middle of a sentence and break the reader's framing.
bool usbNmeaMuted();