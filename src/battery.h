#pragma once

// Battery voltage sense - a 1S LiPo through a 1:2 divider into the C6 ADC.
// See config.h for the wiring and the calibration, and HARDWARE.md for the
// charging module this rover is powered from.
//
// Deliberately not a fuel gauge: the pack voltage under a receiver's current
// spikes is not a precise charge, and the dashboard says so by showing a
// rounded percent rather than millivolts of truth.

#include <stdint.h>

// Start the ADC and take the first average. Call once from setup().
void batteryBegin();

// Take a fresh average every BATTERY_SAMPLE_MS. Call from loop(); it is a
// no-op between samples, and a no-op entirely when USE_BATTERY is 0.
void batteryTick();

// Smoothed pack voltage in volts, 0.0 when nothing has been measured yet
// (USE_BATTERY=0, or before the first average).
float batteryVoltage();

// Estimated state of charge, 0..100, from the 1S LiPo discharge curve.
// 0 when no reading is available yet.
uint8_t batteryPercent();

// Colour level for the dashboard and the stats line.
enum BatteryLevel : uint8_t {
  BATTERY_LEVEL_OK = 0,
  BATTERY_LEVEL_LOW = 1,       // below BATTERY_LOW_V
  BATTERY_LEVEL_CRITICAL = 2,  // below BATTERY_CRITICAL_V
};
BatteryLevel batteryLevel();