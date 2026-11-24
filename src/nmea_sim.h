#pragma once

#include <stddef.h>
#include <stdint.h>

// NMEA simulator - bench stand-in for a real receiver (build with
// -DUSE_NMEA_SIM=1, see the xiao_esp32c6_sim env). Emits GGA / GSA / GST / RMC
// at 1 Hz with a fixed RTK-FIX position so the whole phone link can be tested
// with nothing wired to D6/D7.

#define QUEUE_SZ 1024

void nmeaSimBegin(void);
// Call from loop() once per iteration - generates a new epoch at 1 Hz.
void nmeaSimTick(void);
int nmeaSimAvailable(void);
int nmeaSimRead(void);
