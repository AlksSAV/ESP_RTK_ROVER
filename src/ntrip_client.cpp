// NTRIP client - see ntrip_client.h.
//
// Fetches RTCM3 corrections from an NTRIP caster over HTTP and feeds them to
// the GNSS receiver. Runs alongside the BLE/Wi-Fi bridge: the rover no longer
// depends on the phone for corrections.
//
// Settings are stored in NVS and edited from the dashboard. The client
// connects to the caster, sends an HTTP GET with Basic Auth, and receives a
// stream of RTCM3 messages. GGA is sent back to the caster for VRS mountpoints.

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClient.h>

#include "config.h"
#include "gnss_settings.h"  // usbNmeaMuted()
#include "ntrip_client.h"

// Implemented in main.cpp - writes RTCM3 directly to the GNSS UART.
extern void gnssUartWrite(const uint8_t *data, size_t len);

#if USE_NTRIP

#if DEBUG_USB
#define DBG(...)                  \
  do {                            \
    if (!usbNmeaMuted())          \
      Serial.printf(__VA_ARGS__); \
  } while (0)
#else
#define DBG(...) ((void)0)
#endif

static Preferences prefs;
static WiFiClient ntripClient;
static NtripSettings settings;
static uint32_t lastGgaMs = 0;
static uint32_t lastConnectMs = 0;
static bool connected = false;
static char statusMsg[48] = "disabled";

// --------------------------------------------------------------------------
// NVS persistence
// --------------------------------------------------------------------------

void ntripLoadSettings(NtripSettings *out) {
  memset(out, 0, sizeof(*out));
  out->port = 2101;
  out->ggaInterval = 10;
  prefs.begin("ntrip", true);

  out->enabled = prefs.getBool("enabled", false);
  out->port = prefs.getUShort("port", 2101);
  out->ggaInterval = prefs.getUShort("ggaInt", 10);

  prefs.getString("host", out->host, sizeof(out->host));
  prefs.getString("mount", out->mountpoint, sizeof(out->mountpoint));
  prefs.getString("user", out->username, sizeof(out->username));
  prefs.getString("pass", out->password, sizeof(out->password));

  prefs.end();
}

void ntripSaveSettings(const NtripSettings *s) {
  prefs.begin("ntrip", false);

  prefs.putBool("enabled", s->enabled);
  prefs.putUShort("port", s->port);
  prefs.putUShort("ggaInt", s->ggaInterval);
  prefs.putString("host", s->host);
  prefs.putString("mount", s->mountpoint);
  prefs.putString("user", s->username);
  prefs.putString("pass", s->password);

  prefs.end();

  settings = *s;

  // Force a reconnect with the new settings.
  connected = false;
  lastConnectMs = 0;
  if (ntripClient.connected()) ntripClient.stop();

  DBG("[NTRIP] saved: enabled=%d host=%s:%u mount=%s\n", s->enabled, s->host,
      s->port, s->mountpoint);
}

void ntripLoadWifiSta(char *ssid, size_t ssidMax, char *pass, size_t passMax) {
  if (ssidMax) ssid[0] = '\0';
  if (passMax) pass[0] = '\0';
  prefs.begin("ntrip", true);
  prefs.getString("staSsid", ssid, ssidMax);
  prefs.getString("staPass", pass, passMax);
  prefs.end();
}

void ntripSaveWifiSta(const char *ssid, const char *pass) {
  prefs.begin("ntrip", false);
  prefs.putString("staSsid", ssid);
  prefs.putString("staPass", pass);
  prefs.end();

  DBG("[WiFi STA] saved SSID: %s\n", ssid);
}

// --------------------------------------------------------------------------
// NTRIP client state machine
// --------------------------------------------------------------------------

static String base64Encode(const String &in) {
  static const char *b64 =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  String out;
  int val = 0, valb = -6;
  for (unsigned char c : in) {
    val = (val << 8) + c;
    valb += 8;
    while (valb >= 0) {
      out += b64[(val >> valb) & 0x3F];
      valb -= 6;
    }
  }
  if (valb > -6) out += b64[((val << 8) >> (valb + 8)) & 0x3F];
  while (out.length() % 4) out += '=';
  return out;
}

static void connectToCaster() {
  if (WiFi.status() != WL_CONNECTED) {
    strlcpy(statusMsg, "wifi down", sizeof(statusMsg));
    return;
  }

  if (settings.host[0] == '\0') {
    strlcpy(statusMsg, "no host", sizeof(statusMsg));
    return;
  }

  DBG("[NTRIP] connecting: %s:%u %s\n", settings.host, settings.port,
      settings.mountpoint);
  strlcpy(statusMsg, "connecting", sizeof(statusMsg));

  if (!ntripClient.connect(settings.host, settings.port)) {
    DBG("[NTRIP] connect failed\n");
    strlcpy(statusMsg, "connect failed", sizeof(statusMsg));
    return;
  }

  String auth = base64Encode(String(settings.username) + ":" +
                                   String(settings.password));
  String request = "GET /" + String(settings.mountpoint) + " HTTP/1.1\r\n";
  request += "Host: " + String(settings.host) + "\r\n";
  request += "Ntrip-Version: Ntrip/2.0\r\n";
  request += "User-Agent: ESP_RTK_ROVER/1.0\r\n";
  if (auth.length() > 0) request += "Authorization: Basic " + auth + "\r\n";
  request += "\r\n";

  ntripClient.print(request);

  // Wait for the response headers. The caster sends "ICY 200 OK" or
  // "HTTP/1.1 200 OK" followed by the RTCM3 stream.
  uint32_t deadline = millis() + 5000;
  String line;
  while (millis() < deadline) {
    if (ntripClient.available()) {
      char c = ntripClient.read();
      if (c == '\n') {
        line.trim();
        if (line.length() == 0) break;
        DBG("[NTRIP] header: %s\n", line.c_str());
        line = "";
      } else {
        line += c;
      }
    }
  }

  connected = true;
  strlcpy(statusMsg, "connected", sizeof(statusMsg));
  DBG("[NTRIP] connected\n");
}

void ntripBegin() {
  ntripLoadSettings(&settings);

  if (!settings.enabled) {
    DBG("[NTRIP] disabled\n");
    return;
  }

  connectToCaster();
}

void ntripFeedGga(const char *ggaSentence) {
  if (!settings.enabled || !connected) return;
  if (settings.ggaInterval == 0) return;

  uint32_t now = millis();
  if (now - lastGgaMs < (uint32_t)settings.ggaInterval * 1000) return;
  lastGgaMs = now;

  ntripClient.println(ggaSentence);
}

void ntripFeed() {
  if (!settings.enabled) return;

  // Detect a dropped connection and retry every 5 seconds.
  if (!connected || !ntripClient.connected()) {
    if (connected) {
      connected = false;
      strlcpy(statusMsg, "disconnected", sizeof(statusMsg));
    }
    uint32_t now = millis();
    if (now - lastConnectMs < 5000) return;
    lastConnectMs = now;
    connectToCaster();
    return;
  }

  // Read RTCM3 data from the caster and write it to the GNSS UART.
  while (ntripClient.available() > 0) {
    uint8_t buf[512];
    size_t n = ntripClient.read(buf, sizeof(buf));
    if (n > 0) gnssUartWrite(buf, n);
  }
}

bool ntripActive() { return connected; }

const char *ntripStatus() { return statusMsg; }

#else  // USE_NTRIP == 0 - stubs

void ntripLoadSettings(NtripSettings *out) {
  out->enabled = false;
  out->port = 2101;
  out->mountpoint[0] = '\0';
  out->username[0] = '\0';
  out->password[0] = '\0';
  out->ggaInterval = 10;
}
void ntripSaveSettings(const NtripSettings *s) { (void)s; }
void ntripLoadWifiSta(char *ssid, size_t ssidMax, char *pass, size_t passMax) {
  if (ssidMax) ssid[0] = '\0';
  if (passMax) pass[0] = '\0';
}
void ntripSaveWifiSta(const char *ssid, const char *pass) {
  (void)ssid;
  (void)pass;
}
void ntripBegin() {}
void ntripFeedGga(const char *ggaSentence) { (void)ggaSentence; }
void ntripFeed() {}
bool ntripActive() { return false; }
const char *ntripStatus() { return "disabled"; }

#endif  // USE_NTRIP