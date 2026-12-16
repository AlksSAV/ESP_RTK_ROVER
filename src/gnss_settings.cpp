// NVS persistence for the receiver settings - see gnss_settings.h.

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

#include "gnss_settings.h"

namespace {
constexpr const char *kNamespace = "gnss";

// A baud value outside this range is a typo or a blank field, not a UART rate.
bool baudValid(uint32_t baud) { return baud >= 1200 && baud <= 921600; }
}  // namespace

void gnssLoadSettings(GnssSettings *out) {
  memset(out, 0, sizeof(*out));
  out->proto = GNSS_PROTO_AUTO;
  out->baud = GNSS_BAUD;
  out->baselineCm = GNSS_UM982_BASELINE_CM;
  out->poleLenCm = GNSS_POLE_LEN_CM;

  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return;

  out->proto = prefs.getUChar("proto", GNSS_PROTO_AUTO);
  const uint32_t baud = prefs.getULong("baud", GNSS_BAUD);
  if (baudValid(baud)) out->baud = baud;
  prefs.getString("port", out->port, sizeof(out->port));
  out->baselineCm = prefs.getUShort("base", GNSS_UM982_BASELINE_CM);
  out->poleLenCm = prefs.getUShort("pole", GNSS_POLE_LEN_CM);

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