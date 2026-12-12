#include "status_led.h"

#include <Arduino.h>

#include "config.h"

#if USE_RGB_STATUS_LED

namespace {

struct Rgb {
  uint8_t r, g, b;
};

Rgb channelsOf(RgbColor color) {
  switch (color) {
    case RGB_RED:
      return {255, 0, 0};
    case RGB_GREEN:
      return {0, 255, 0};
    case RGB_BLUE:
      return {0, 0, 255};
    case RGB_YELLOW:
      return {255, 180, 0};
    default:
      return {0, 0, 0};
  }
}

// One channel: scale by LED_RGB_BRIGHTNESS, then invert for the common anode.
void writeChannel(uint8_t pin, uint8_t value) {
  const uint32_t duty = (uint32_t)value * LED_RGB_BRIGHTNESS / 255;
  ledcWrite(pin, LED_RGB_ACTIVE_LOW ? 255 - duty : duty);
}

}  // namespace

void rgbLedInit() {
  ledcAttach(PIN_LED_R, LED_RGB_PWM_HZ, 8);
  ledcAttach(PIN_LED_G, LED_RGB_PWM_HZ, 8);
  ledcAttach(PIN_LED_B, LED_RGB_PWM_HZ, 8);
  rgbLedShow(RGB_OFF);
}

void rgbLedShow(RgbColor color) {
  const Rgb c = channelsOf(color);
  writeChannel(PIN_LED_R, c.r);
  writeChannel(PIN_LED_G, c.g);
  writeChannel(PIN_LED_B, c.b);
}

#else

void rgbLedInit() {}
void rgbLedShow(RgbColor) {}

#endif
