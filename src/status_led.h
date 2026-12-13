#pragma once

#include <stdint.h>

// ---------------------------------------------------------------------------
// RGB status LED
// ---------------------------------------------------------------------------
// Three-colour LED with a common anode (the part esp32-xbee drives): the common
// pin goes to 3V3 and each colour lights up when its GPIO is pulled low, so
// every channel is an inverted PWM output.
//
// Pins, polarity and brightness live in config.h. With USE_RGB_STATUS_LED=0
// both functions compile to nothing, so callers need no #if.

// Only the three primaries exist: the part has no second or third die to mix
// yellow from, and a mixed colour is indistinguishable from a dim one on a
// pole in daylight.
enum RgbColor : uint8_t {
  RGB_OFF,
  RGB_RED,
  RGB_GREEN,
  RGB_BLUE,
};

void rgbLedInit();
void rgbLedShow(RgbColor color);
