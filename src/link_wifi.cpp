// Wi-Fi AP + WebSocket transport - the browser side of the bridge.
//
// Runs in parallel with BLE: the C6 shares one RF front-end between the two
// radios, time-slicing between them, which is fine at NMEA/RTCM byte rates.
//
//   HTTP (port 80)  serves the dashboard page - a phone connects to the AP,
//                   opens http://192.168.4.1/ and gets the same monitor the
//                   PC uses over Web Bluetooth.
//   WS   (port 81)  binary frames: NMEA out, RTCM/commands in.
//   HTTP /api/settings  GET returns NTRIP/Wi-Fi settings as JSON,
//                       POST saves form-urlencoded settings to NVS.
//
// When NTRIP is enabled, the ESP32 also connects to an external Wi-Fi network
// (STA mode, parallel to the AP) to reach the caster.

#include <Arduino.h>
#include <freertos/stream_buffer.h>

#include "config.h"

#if USE_WIFI_AP

#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>

#include "web_dashboard.h"  // RTK_DASHBOARD[] PROGMEM - generated from web/rtk-monitor.html
#include "gnss_settings.h"
#if USE_NTRIP
#include "ntrip_client.h"
#endif

#if DEBUG_USB
#define DBG(...) Serial.printf(__VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

static WebSocketsServer wsServer(WEBSOCKET_PORT);
static WebServer httpServer(80);

// Same pattern as the BLE link: the WebSocket callback must not block on the
// UART, so incoming frames land in a stream buffer and the loop drains them.
static StreamBufferHandle_t wsDownlink = nullptr;

// onEvent runs inside wsServer.loop(), i.e. in loopTask - no ISR, no
// cross-task race, so a plain counter is enough.
static uint8_t clientCount = 0;

static void onWsEvent(uint8_t num, WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      clientCount++;
      DBG("[WS] client %u connected (%u total)\n", num, clientCount);
      break;
    case WStype_DISCONNECTED:
      if (clientCount > 0) clientCount--;
      // Same reasoning as the BLE link: corrections queued for a client that is
      // gone are stale by definition, and the next client would receive them as
      // if they had just arrived - pushing old RTCM into the receiver right
      // after reconnect. Only when the LAST client leaves: the buffer is shared,
      // so its contents cannot be attributed to one of several browsers.
      if (clientCount == 0 && wsDownlink) xStreamBufferReset(wsDownlink);
      DBG("[WS] client %u disconnected (%u total)\n", num, clientCount);
      break;
    case WStype_TEXT:
    case WStype_BIN:
      if (wsDownlink && len)
        xStreamBufferSend(wsDownlink, payload, len, 0);
      break;
    default:
      break;
  }
}

// Escape a string for JSON output (quotes and backslashes only).
static String jsonEscape(const char *s) {
  String out;
  for (const char *p = s; *p; ++p) {
    if (*p == '"' || *p == '\\') out += '\\';
    out += *p;
  }
  return out;
}

// Receiver settings: protocol, target baud, receiver port, UM982 baseline.
// Stored in NVS and applied on the next boot.
static void handleGetGnss() {
  GnssSettings s;
  gnssLoadSettings(&s);

  String json = "{";
  json += "\"proto\":" + String((unsigned)s.proto) + ",";
  json += "\"baud\":" + String((unsigned long)s.baud) + ",";
  json += "\"port\":\"" + jsonEscape(s.port) + "\",";
  json += "\"baselineCm\":" + String(s.baselineCm) + ",";
  json += "\"poleLenCm\":" + String(s.poleLenCm) + ",";
  json += "\"rateHz\":" + String((unsigned)s.rateHz);
  json += "}";
  httpServer.send(200, "application/json", json);
}

static void handlePostGnss() {
  GnssSettings s;
  gnssLoadSettings(&s);

  if (httpServer.hasArg("proto")) {
    const long proto = httpServer.arg("proto").toInt();
    s.proto = (proto >= GNSS_PROTO_AUTO && proto <= GNSS_PROTO_UNICORE)
                  ? (uint8_t)proto
                  : GNSS_PROTO_AUTO;
  }
  if (httpServer.hasArg("baud")) {
    const long baud = httpServer.arg("baud").toInt();
    if (baud >= 1200 && baud <= 921600) s.baud = (uint32_t)baud;
  }
  if (httpServer.hasArg("port")) {
    String port = httpServer.arg("port");
    port.trim();
    strlcpy(s.port, port.c_str(), sizeof(s.port));
  }
  if (httpServer.hasArg("baselineCm")) {
    const long base = httpServer.arg("baselineCm").toInt();
    if (base >= 0 && base <= 65535) s.baselineCm = (uint16_t)base;
  }
  if (httpServer.hasArg("poleLenCm")) {
    const long pole = httpServer.arg("poleLenCm").toInt();
    if (pole >= 0 && pole <= 65535) s.poleLenCm = (uint16_t)pole;
  }
  if (httpServer.hasArg("rateHz")) {
    // Anything outside the supported set is snapped to the nearest one rather
    // than refused: the field is a select in the dashboard, but a stale or
    // hand-written request must not leave the rover at a rate it cannot do.
    const long rate = httpServer.arg("rateHz").toInt();
    s.rateHz = gnssRateSanitize((uint8_t)rate);
  }

  gnssSaveSettings(&s);
  DBG("[GNSS] settings saved: proto=%u baud=%lu port=%s base=%u pole=%u rate=%u\n",
      (unsigned)s.proto, (unsigned long)s.baud,
      s.port[0] ? s.port : "default", (unsigned)s.baselineCm,
      (unsigned)s.poleLenCm, (unsigned)s.rateHz);
  httpServer.send(200, "application/json", "{\"ok\":true}");
}

#if USE_NTRIP
static void handleGetSettings() {
  NtripSettings s;
  ntripLoadSettings(&s);
  char staSsid[32], staPass[64];
  ntripLoadWifiSta(staSsid, sizeof(staSsid), staPass, sizeof(staPass));

  String json = "{";
  json += "\"enabled\":" + String(s.enabled ? "true" : "false") + ",";
  json += "\"host\":\"" + jsonEscape(s.host) + "\",";
  json += "\"port\":" + String(s.port) + ",";
  json += "\"mountpoint\":\"" + jsonEscape(s.mountpoint) + "\",";
  json += "\"username\":\"" + jsonEscape(s.username) + "\",";
  json += "\"password\":\"" + jsonEscape(s.password) + "\",";
  json += "\"ggaInterval\":" + String(s.ggaInterval) + ",";
  json += "\"staSsid\":\"" + jsonEscape(staSsid) + "\",";
  json += "\"staPass\":\"" + jsonEscape(staPass) + "\",";
  json += "\"wifiConnected\":" + String(WiFi.status() == WL_CONNECTED ? "true" : "false") + ",";
  json += "\"staIp\":\"" + WiFi.localIP().toString() + "\",";
  json += "\"ntripStatus\":\"" + String(ntripStatus()) + "\"";
  json += "}";

  httpServer.send(200, "application/json", json);
}

static void handlePostSettings() {
  NtripSettings s;
  s.enabled = httpServer.hasArg("enabled") && httpServer.arg("enabled") == "1";
  s.port = (uint16_t)httpServer.arg("port").toInt();
  if (s.port == 0) s.port = 2101;
  s.ggaInterval = (uint16_t)httpServer.arg("ggaInterval").toInt();

  strlcpy(s.host, httpServer.arg("host").c_str(), sizeof(s.host));
  strlcpy(s.mountpoint, httpServer.arg("mountpoint").c_str(), sizeof(s.mountpoint));
  strlcpy(s.username, httpServer.arg("username").c_str(), sizeof(s.username));
  strlcpy(s.password, httpServer.arg("password").c_str(), sizeof(s.password));

  ntripSaveSettings(&s);

  // Wi-Fi STA settings.
  String ssid = httpServer.arg("staSsid");
  String pass = httpServer.arg("staPass");
  ntripSaveWifiSta(ssid.c_str(), pass.c_str());

  // Reconnect STA if credentials changed.
  if (ssid.length() > 0) {
    WiFi.disconnect();
    WiFi.begin(ssid.c_str(), pass.c_str());
    DBG("[WiFi] STA connecting to %s\n", ssid.c_str());
  } else {
    WiFi.disconnect();
  }

  httpServer.send(200, "application/json", "{\"ok\":true}");
}
#endif

void linkWiFiBegin() {
  wsDownlink = xStreamBufferCreate(BLE_DOWNLINK_BUF, 1);

#if USE_NTRIP
  WiFi.mode(WIFI_AP_STA);
#else
  WiFi.mode(WIFI_AP);
#endif
  WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASS);
  DBG("[WiFi] AP \"%s\" at %s\n", WIFI_AP_SSID,
      WiFi.softAPIP().toString().c_str());

#if USE_NTRIP
  // Connect to an external Wi-Fi network for NTRIP if configured.
  char staSsid[32], staPass[64];
  ntripLoadWifiSta(staSsid, sizeof(staSsid), staPass, sizeof(staPass));
  if (staSsid[0] != '\0') {
    WiFi.setAutoReconnect(true);
    WiFi.begin(staSsid, staPass);
    DBG("[WiFi] STA connecting to \"%s\"\n", staSsid);
  }

  httpServer.on("/api/settings", HTTP_GET, handleGetSettings);
  httpServer.on("/api/settings", HTTP_POST, handlePostSettings);
#endif

  httpServer.on("/api/gnss", HTTP_GET, handleGetGnss);
  httpServer.on("/api/gnss", HTTP_POST, handlePostGnss);

  // send_P streams from flash in chunks - the page never lands in RAM.
  httpServer.on("/", []() {
    httpServer.send_P(200, "text/html", RTK_DASHBOARD);
  });
  httpServer.begin();

  wsServer.begin();
  wsServer.onEvent(onWsEvent);
  DBG("[WS] listening on port %d\n", WEBSOCKET_PORT);
}

bool linkWiFiReady() { return clientCount > 0; }

bool linkWiFiWrite(const uint8_t *data, size_t len) {
  if (clientCount == 0) return false;
  return wsServer.broadcastBIN(data, len);
}

size_t linkWiFiRead(uint8_t *buf, size_t max) {
  if (!wsDownlink || xStreamBufferBytesAvailable(wsDownlink) == 0) return 0;
  return xStreamBufferReceive(wsDownlink, buf, max, 0);
}

// Pump HTTP and WebSocket state machines; call from loop().
void linkWiFiFeed() {
  httpServer.handleClient();
  wsServer.loop();
}

#else  // USE_WIFI_AP == 0 - stubs so the bridge compiles either way

void linkWiFiBegin() {}
bool linkWiFiReady() { return false; }
bool linkWiFiWrite(const uint8_t *data, size_t len) {
  (void)data;
  (void)len;
  return true;
}
size_t linkWiFiRead(uint8_t *buf, size_t max) {
  (void)buf;
  (void)max;
  return 0;
}
void linkWiFiFeed() {}

#endif