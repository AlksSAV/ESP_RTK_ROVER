#include "display.h"

#include "config.h"

#if USE_DISPLAY

#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>

#include "battery.h"
#include "bridge.h"
#include "gnss_fix.h"
#include "gnss_init.h"
#include "ntrip_client.h"

#if DISPLAY_SSD1306
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE,
                                         PIN_DISPLAY_SCL, PIN_DISPLAY_SDA);
#else
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE,
                                        PIN_DISPLAY_SCL, PIN_DISPLAY_SDA);
#endif

namespace {

const char *fixLabel(GnssFix fix) {
  switch (fix) {
    case GNSS_FIX_FIXED:
      return "RTK FIXED";
    case GNSS_FIX_FLOAT:
      return "RTK FLOAT";
    case GNSS_FIX_SINGLE:
      return "SINGLE";
    default:
      return "NO FIX";
  }
}

void initLine(char *out, size_t outLen) {
  const GnssInitStatus &st = gnssInitStatus();
  switch (st.result) {
    case GNSS_INIT_NO_REPLY:
      strlcpy(out, "Init: NO REPLY", outLen);
      break;
    case GNSS_INIT_WARN:
      snprintf(out, outLen, "Init: WARN x%u", (unsigned)st.rejected);
      break;
    case GNSS_INIT_SKIPPED:
      strlcpy(out, "Init: skipped", outLen);
      break;
    default:
      if (st.model[0])
        snprintf(out, outLen, "Init: %s", st.model);
      else
        strlcpy(out, "Init: OK", outLen);
      break;
  }
}

void batteryLine(char *out, size_t outLen) {
  const float v = batteryVoltage();
  if (v <= 0.0f) {
    strlcpy(out, "Bat: --", outLen);
    return;
  }
  const BatteryLevel lvl = batteryLevel();
  const char *tag = lvl == BATTERY_LEVEL_CRITICAL
                        ? " CRIT"
                        : (lvl == BATTERY_LEVEL_LOW ? " LOW" : "");
  snprintf(out, outLen, "Bat: %.2fV %u%%%s", v, (unsigned)batteryPercent(),
           tag);
}

void drawStatus() {
  char init[48];
  char bat[48];
  char ntrip[48];
  initLine(init, sizeof(init));
  batteryLine(bat, sizeof(bat));
  snprintf(ntrip, sizeof(ntrip), "NTRIP: %s", ntripStatus());

  u8g2.clearBuffer();

  // Header: product name on the left, active transport on the right.
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 9, "ESP-RTK");
  const char *link = bridgeName();
  const int16_t linkW = u8g2.getUTF8Width(link);
  if (linkW <= 128) u8g2.drawStr(128 - linkW, 9, link);

  // Fix category is the main thing readable at arm's length.
  u8g2.setFont(u8g2_font_9x15B_tf);
  u8g2.drawStr(0, 27, fixLabel(gnssFixState()));

  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 39, init);
  u8g2.drawStr(0, 50, bat);
  u8g2.drawStr(0, 61, ntrip);

  u8g2.sendBuffer();
}

}  // namespace

void displayBegin() {
  Wire.begin(PIN_DISPLAY_SDA, PIN_DISPLAY_SCL);
  Wire.setClock(DISPLAY_I2C_HZ);
  u8g2.setI2CAddress(DISPLAY_I2C_ADDR << 1);
  u8g2.begin();
  u8g2.setContrast(DISPLAY_CONTRAST);

  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_9x15B_tf);
  u8g2.drawStr(0, 23, "ESP-RTK");
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 40, "starting...");
  u8g2.sendBuffer();
}

void displayTask() {
  static uint32_t lastPollMs = 0;
  static char lastSig[160] = "";
  static bool haveDrawn = false;

  const uint32_t now = millis();
  if (haveDrawn && now - lastPollMs < DISPLAY_POLL_MS) return;
  lastPollMs = now;

  const GnssInitStatus &st = gnssInitStatus();
  char sig[160];
  snprintf(sig, sizeof(sig), "%u|%u|%u|%s|%u|%u|%s|%s", (unsigned)gnssFixState(),
           (unsigned)st.result, (unsigned)st.rejected, st.model,
           (unsigned)batteryPercent(), (unsigned)(batteryVoltage() * 100.0f),
           bridgeName(), ntripStatus());
  if (haveDrawn && strcmp(sig, lastSig) == 0) return;
  strlcpy(lastSig, sig, sizeof(lastSig));
  haveDrawn = true;
  drawStatus();
}

#else

void displayBegin() {}
void displayTask() {}

#endif
