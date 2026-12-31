// NVS persistence for the receiver settings - see gnss_settings.h.

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

#include "gnss_settings.h"

namespace {
constexpr const char *kNamespace = "gnss";

// A baud value outside this range is a typo or a blank field, not a UART rate.
bool baudValid(uint32_t baud) { return baud >= 1200 && baud <= 921600; }

// The log period each supported rate asks for, indexed like kGnssRates. ComNav
// and Unicore both spell their NMEA rate as a period in seconds; ComNav
// accepts exactly these values for an ONTIME trigger (V3.1 2.2.14).
const char *const kRatePeriod[] = {"1", "0.5", "0.2", "0.1"};
}  // namespace

uint8_t gnssRateSanitize(uint8_t rateHz) {
  for (uint8_t r : kGnssRates)
    if (r == rateHz) return rateHz;
  // Nearest supported rate, so 3 lands on 2 and 7 on 5 rather than being
  // rejected outright - the receiver is configured either way.
  uint8_t best = kGnssRates[0];
  for (uint8_t r : kGnssRates)
    if (abs(r - rateHz) < abs(best - rateHz)) best = r;
  return best;
}

const char *gnssRatePeriod(uint8_t rateHz) {
  for (size_t i = 0; i < sizeof(kGnssRates); ++i)
    if (kGnssRates[i] == gnssRateSanitize(rateHz)) return kRatePeriod[i];
  return kRatePeriod[0];
}

uint16_t gnssRateMeasureMs(uint8_t rateHz) {
  // CFG-RATE measRate is a period in milliseconds (HPG 2.10 6.9.16).
  return (uint16_t)(1000u / gnssRateSanitize(rateHz));
}

uint8_t gnssGsvEpochs(uint8_t rateHz) {
  return (uint8_t)(kGsvPeriodSec * gnssRateSanitize(rateHz));
}

void gnssFormatCmd(char *out, size_t outLen, const char *fmt,
                   const char *port, uint8_t rateHz) {
  size_t o = 0;
  for (const char *p = fmt; *p; ++p) {
    if (*p != '{') {
      if (o + 1 < outLen) out[o++] = *p;
      continue;
    }
    const char *end = strchr(p, '}');
    if (!end) {
      if (o + 1 < outLen) out[o++] = *p;
      continue;
    }
    const size_t nameLen = (size_t)(end - p - 1);
    char value[16];
    if (nameLen == 4 && strncmp(p + 1, "port", 4) == 0)
      strlcpy(value, port ? port : "", sizeof(value));
    else if (nameLen == 4 && strncmp(p + 1, "rate", 4) == 0)
      snprintf(value, sizeof(value), "%u", (unsigned)gnssRateSanitize(rateHz));
    else if (nameLen == 6 && strncmp(p + 1, "period", 6) == 0)
      strlcpy(value, gnssRatePeriod(rateHz), sizeof(value));
    else if (nameLen == 4 && strncmp(p + 1, "slow", 4) == 0)
      snprintf(value, sizeof(value), "%u", (unsigned)kGsvPeriodSec);
    else
      snprintf(value, sizeof(value), "%.*s", (int)(nameLen + 2), p);  // keep it
    size_t vl = strlen(value);
    if (o + vl >= outLen) break;
    memcpy(out + o, value, vl);
    o += vl;
    p = end;
  }
  out[o] = '\0';
}

void gnssLoadSettings(GnssSettings *out) {
  memset(out, 0, sizeof(*out));
  out->proto = GNSS_PROTO_AUTO;
  out->baud = GNSS_BAUD;
  out->baselineCm = GNSS_UM982_BASELINE_CM;
  out->poleLenCm = GNSS_POLE_LEN_CM;
  out->rateHz = GNSS_RATE_HZ;

  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return;

  out->proto = prefs.getUChar("proto", GNSS_PROTO_AUTO);
  const uint32_t baud = prefs.getULong("baud", GNSS_BAUD);
  if (baudValid(baud)) out->baud = baud;
  prefs.getString("port", out->port, sizeof(out->port));
  out->baselineCm = prefs.getUShort("base", GNSS_UM982_BASELINE_CM);
  out->poleLenCm = prefs.getUShort("pole", GNSS_POLE_LEN_CM);
  out->rateHz = gnssRateSanitize(prefs.getUChar("rate", GNSS_RATE_HZ));
  out->aimValid = prefs.getBool("aimOk", false);
  out->aimLatE7 = prefs.getLong("aimLat", 0);
  out->aimLonE7 = prefs.getLong("aimLon", 0);
  out->aimHaeMm = prefs.getLong("aimHae", 0);

  prefs.end();

  if (out->proto > GNSS_PROTO_UNICORE) out->proto = GNSS_PROTO_AUTO;
}

void gnssSaveSettings(const GnssSettings *s) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return;

  prefs.putUChar("proto", s->proto);
  prefs.putULong("baud", baudValid(s->baud) ? s->baud : GNSS_BAUD);
  prefs.putString("port", s->port);
  prefs.putUShort("base", s->baselineCm);
  prefs.putUShort("pole", s->poleLenCm);
  prefs.putUChar("rate", gnssRateSanitize(s->rateHz));
  prefs.putBool("aimOk", s->aimValid);
  prefs.putLong("aimLat", s->aimLatE7);
  prefs.putLong("aimLon", s->aimLonE7);
  prefs.putLong("aimHae", s->aimHaeMm);

  prefs.end();
}

const char *gnssProtoName(uint8_t proto) {
  switch (proto) {
    case GNSS_PROTO_COMNAV:
      return "ComNav";
    case GNSS_PROTO_UBX:
      return "u-blox";
    case GNSS_PROTO_UNICORE:
      return "Unicore";
    default:
      return "auto";
  }
}

// ---------------------------------------------------------------------------
// USB NMEA output - see gnss_settings.h
// ---------------------------------------------------------------------------
// Its own namespace on purpose: the receiver settings are applied at boot by
// the init sequence, this one is applied by main.cpp before the bridge starts,
// and a flag written by the dashboard must not be swept along by a save of
// something unrelated.
namespace {
constexpr const char *kSysNamespace = "sys";
// Latched by usbNmeaLoad() and read by every DBG() macro: the port is either
// the console or the NMEA output, and while it is the latter nothing else may
// write to it.
bool gUsbNmeaMuted = false;
}

void usbNmeaLoad(bool *out) {
  *out = false;
  gUsbNmeaMuted = false;
  Preferences prefs;
  if (!prefs.begin(kSysNamespace, true)) return;
  *out = prefs.getBool("usbNmea", false);
  gUsbNmeaMuted = *out;
  prefs.end();
}

void usbNmeaSave(bool on) {
  Preferences prefs;
  if (!prefs.begin(kSysNamespace, false)) return;
  prefs.putBool("usbNmea", on);
  prefs.end();
}

bool usbNmeaMuted() { return gUsbNmeaMuted; }