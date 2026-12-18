// Battery voltage sense - see battery.h.

#include <Arduino.h>

#include "battery.h"
#include "config.h"

#if USE_BATTERY

namespace {

// 1S LiPo discharge curve, voltage -> percent, descending. The knee is steep
// at both ends and flat in the middle; the table is what the owner accepts as
// "accurate to ~10 %", interpolated linearly between the points.
struct CurvePoint {
  float volts;
  uint8_t percent;
};
constexpr CurvePoint kCurve[] = {
  {4.20f, 100},
  {3.95f,  75},
  {3.85f,  55},
  {3.75f,  35},
  {3.65f,  18},
  {3.50f,   5},
  {3.30f,   0},
};

float smoothedV = 0.0f;
uint32_t lastSampleMs = 0;

}  // namespace

void batteryBegin() {
  // First average right away, so the stats line and the dashboard have a
  // value before the first BATTERY_SAMPLE_MS elapses.
  batteryTick();
}

void batteryTick() {
  const uint32_t now = millis();
  if (lastSampleMs != 0 && now - lastSampleMs < BATTERY_SAMPLE_MS) return;
  lastSampleMs = now;

  uint32_t sum = 0;
  for (uint8_t i = 0; i < BATTERY_AVG_SAMPLES; ++i)
    sum += analogReadMilliVolts(PIN_BATTERY);

  const float pinV = (sum / (float)BATTERY_AVG_SAMPLES) / 1000.0f;
  const float v = pinV * BATTERY_DIVIDER;

  smoothedV = smoothedV > 0.0f
                ? smoothedV + (v - smoothedV) * BATTERY_EMA_ALPHA
                : v;
}

float batteryVoltage() { return smoothedV; }

uint8_t batteryPercent() {
  const float v = smoothedV;
  if (v <= 0.0f) return 0;

  // Above the top of the table the pack is full; below the bottom it is empty.
  if (v >= kCurve[0].volts) return 100;
  if (v <= kCurve[sizeof(kCurve) / sizeof(kCurve[0]) - 1].volts) return 0;

  for (size_t i = 0; i + 1 < sizeof(kCurve) / sizeof(kCurve[0]); ++i) {
    const CurvePoint &hi = kCurve[i];
    const CurvePoint &lo = kCurve[i + 1];
    if (v <= hi.volts && v >= lo.volts) {
      const float t = (hi.volts - v) / (hi.volts - lo.volts);
      return (uint8_t)(hi.percent + t * (lo.percent - hi.percent) + 0.5f);
    }
  }
  return 0;
}

BatteryLevel batteryLevel() {
  const float v = smoothedV;
  if (v <= 0.0f) return BATTERY_LEVEL_OK;
  if (v < BATTERY_CRITICAL_V) return BATTERY_LEVEL_CRITICAL;
  if (v < BATTERY_LOW_V) return BATTERY_LEVEL_LOW;
  return BATTERY_LEVEL_OK;
}

#else  // USE_BATTERY == 0 - stubs so the bridge compiles either way

void batteryBegin() {}
void batteryTick() {}
float batteryVoltage() { return 0.0f; }
uint8_t batteryPercent() { return 0; }
BatteryLevel batteryLevel() { return BATTERY_LEVEL_OK; }

#endif