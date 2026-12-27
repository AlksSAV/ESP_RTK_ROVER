#pragma once

// One-shot receiver setup, run from setup() before the bridge starts.
//
// gnssInit() is the dispatcher: it probes the UART for the receiver that is
// attached (ComNav / u-blox / Unicore) and hands over to the matching
// initializer. Each protocol can be compiled out with its GNSS_INIT_* flag in
// config.h; the universal build enables all three.

#include <Arduino.h>

#include "gnss_settings.h"

// Outcome of the sequence, reported so the caller can surface it. The bridge
// starts either way - a phone can still push commands over the downlink - but
// a silent or partially rejecting receiver has to be visible, not inferred
// from missing data minutes later.
enum GnssInitResult : uint8_t {
  GNSS_INIT_OK,         // receiver answered, every command accepted
  GNSS_INIT_WARN,       // receiver answered, but some commands were rejected
  GNSS_INIT_NO_REPLY,   // nothing on the UART - wiring, power or a hung unit
  GNSS_INIT_SKIPPED,    // init compiled out, receiver taken as configured
};

struct GnssInitStatus {
  GnssInitResult result;
  uint8_t rejected;  // commands answered with Invalid / Error!
  uint8_t noReply;   // commands that got no answer where one was expected
  uint8_t proto;     // GnssProto that answered (AUTO when none)
  uint32_t baud;     // UART baud the receiver was left at
  char model[24];    // what answered: "UM960", "K803", "HPG 1.51"
};

// Status of the boot-time init, kept so the dashboard can name the chip that
// was found instead of asking the user to pick a protocol.
const GnssInitStatus &gnssInitStatus();

// Probe the UART and configure whatever answers.
GnssInitStatus gnssInit(HardwareSerial &ser);

// Protocol-specific initializers, called by the dispatcher once the protocol
// and baud are known. foundBaud == 0 lets the initializer scan on its own.
GnssInitStatus gnssInitComNav(HardwareSerial &ser, const GnssSettings &cfg,
                              uint32_t foundBaud);
GnssInitStatus gnssInitUbx(HardwareSerial &ser, const GnssSettings &cfg,
                           uint32_t foundBaud);
GnssInitStatus gnssInitUnicore(HardwareSerial &ser, const GnssSettings &cfg,
                               uint32_t foundBaud);

// One-shot probes used by the dispatcher, each at the baud currently set on
// the UART. They answer "is this receiver speaking that protocol here?".
bool gnssProbeComNav(HardwareSerial &ser, uint32_t waitMs);
bool gnssProbeUbx(HardwareSerial &ser, uint32_t waitMs);
bool gnssProbeUnicore(HardwareSerial &ser, uint32_t waitMs);