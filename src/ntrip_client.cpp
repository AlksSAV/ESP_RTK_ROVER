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
#include <errno.h>
#include <lwip/dns.h>
#include <lwip/ip_addr.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>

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

// Reconnect delay after a failed or dropped connection, and the limit for each
// connection stage. Both are checked against millis() without blocking loop().
static const uint32_t kNtripRetryMs = 5000;
static const uint32_t kNtripStageTimeoutMs = 5000;

static Preferences prefs;
static NtripSettings settings;
static bool connected = false;
static uint32_t lastGgaMs = 0;
static char statusMsg[48] = "disabled";

// Non-blocking connection state machine. DNS, TCP connect, the request write
// and the response headers are all advanced from ntripFeed() without waiting,
// so a slow or silent caster never stalls the bridge or trips the watchdog.
enum NtripState : uint8_t {
  NTRIP_IDLE,
  NTRIP_RESOLVING,
  NTRIP_CONNECTING,
  NTRIP_SENDING,
  NTRIP_HEADERS,
  NTRIP_STREAMING,
};

static NtripState state = NTRIP_IDLE;
static int ntripSock = -1;
static uint32_t stateDeadline = 0;
static uint32_t nextAttemptMs = 0;
static bool attempted = false;
static String request;
static size_t requestSent = 0;
static String headerLine;

static volatile bool dnsDone = false;
static volatile bool dnsOk = false;
static ip_addr_t dnsAddr;
static volatile uint32_t dnsGeneration = 0;

// Wrap-safe millis() comparison: true once `now` has reached `t`.
static bool timeReached(uint32_t now, uint32_t t) {
  return (int32_t)(now - t) >= 0;
}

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

  // Drop the current connection and force an immediate reconnect with the new
  // settings on the next ntripFeed().
  if (ntripSock >= 0) {
    close(ntripSock);
    ntripSock = -1;
  }
  connected = false;
  request = "";
  requestSent = 0;
  headerLine = "";
  state = NTRIP_IDLE;
  dnsGeneration = dnsGeneration + 1;
  attempted = false;
  strlcpy(statusMsg, s->enabled ? "connecting" : "disabled", sizeof(statusMsg));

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

static void failAttempt(const char *msg, uint32_t now) {
  DBG("[NTRIP] %s\n", msg);
  if (ntripSock >= 0) {
    close(ntripSock);
    ntripSock = -1;
  }
  connected = false;
  request = "";
  requestSent = 0;
  headerLine = "";
  state = NTRIP_IDLE;
  dnsGeneration = dnsGeneration + 1;
  strlcpy(statusMsg, msg, sizeof(statusMsg));
  attempted = true;
  nextAttemptMs = now + kNtripRetryMs;
}

static void onDnsFound(const char *name, const ip_addr_t *ipaddr, void *arg) {
  (void)name;
  uint32_t gen = (uint32_t)(uintptr_t)arg;
  if (gen != dnsGeneration) return;
  if (ipaddr) {
    dnsAddr = *ipaddr;
    dnsOk = true;
  } else {
    dnsOk = false;
  }
  dnsDone = true;
}

static void beginRequest(uint32_t now) {
  String auth = base64Encode(String(settings.username) + ":" +
                                   String(settings.password));
  request = "GET /" + String(settings.mountpoint) + " HTTP/1.1\r\n";
  request += "Host: " + String(settings.host) + "\r\n";
  request += "Ntrip-Version: Ntrip/2.0\r\n";
  request += "User-Agent: ESP_RTK_ROVER/1.0\r\n";
  if (auth.length() > 0) request += "Authorization: Basic " + auth + "\r\n";
  request += "\r\n";
  requestSent = 0;
  headerLine = "";
  state = NTRIP_SENDING;
  stateDeadline = now + kNtripStageTimeoutMs;
}

static void startTcpConnect(const ip_addr_t &addr, uint32_t now) {
  sockaddr_storage ss = {};
  socklen_t ssLen = 0;
  int fd = -1;

#if LWIP_IPV6
  if (IP_IS_V6(&addr)) {
    sockaddr_in6 *sin6 = (sockaddr_in6 *)&ss;
    sin6->sin6_family = AF_INET6;
    sin6->sin6_port = htons(settings.port);
    memcpy(&sin6->sin6_addr, ip_2_ip6(&addr)->addr, sizeof(sin6->sin6_addr));
#if LWIP_IPV6_SCOPES
    sin6->sin6_scope_id = ip6_addr_zone(ip_2_ip6(&addr));
#endif
    ssLen = sizeof(sockaddr_in6);
    fd = socket(AF_INET6, SOCK_STREAM, 0);
  } else
#endif
  {
    sockaddr_in *sin = (sockaddr_in *)&ss;
    sin->sin_family = AF_INET;
    sin->sin_port = htons(settings.port);
    sin->sin_addr.s_addr = ip_addr_get_ip4_u32(&addr);
    ssLen = sizeof(sockaddr_in);
    fd = socket(AF_INET, SOCK_STREAM, 0);
  }

  if (fd < 0) {
    failAttempt("socket failed", now);
    return;
  }
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

  int res = connect(fd, (sockaddr *)&ss, ssLen);
  if (res == 0) {
    ntripSock = fd;
    beginRequest(now);
  } else if (errno == EINPROGRESS || errno == EWOULDBLOCK) {
    ntripSock = fd;
    state = NTRIP_CONNECTING;
    stateDeadline = now + kNtripStageTimeoutMs;
  } else {
    close(fd);
    failAttempt("connect failed", now);
  }
}

static void startAttempt(uint32_t now) {
  if (WiFi.status() != WL_CONNECTED) {
    strlcpy(statusMsg, "wifi down", sizeof(statusMsg));
    attempted = true;
    nextAttemptMs = now + kNtripRetryMs;
    return;
  }

  if (settings.host[0] == '\0') {
    strlcpy(statusMsg, "no host", sizeof(statusMsg));
    attempted = true;
    nextAttemptMs = now + kNtripRetryMs;
    return;
  }

  DBG("[NTRIP] connecting: %s:%u %s\n", settings.host, settings.port,
      settings.mountpoint);
  strlcpy(statusMsg, "connecting", sizeof(statusMsg));
  connected = false;
  request = "";
  requestSent = 0;
  headerLine = "";
  dnsDone = false;
  dnsOk = false;

  ip_addr_t addr;
  if (ipaddr_aton(settings.host, &addr)) {
    startTcpConnect(addr, now);
    return;
  }

  uint32_t gen = dnsGeneration + 1;
  dnsGeneration = gen;
  err_t err;
  LOCK_TCPIP_CORE();
  err = dns_gethostbyname(settings.host, &dnsAddr, onDnsFound,
                          (void *)(uintptr_t)gen);
  UNLOCK_TCPIP_CORE();
  if (err == ERR_OK) {
    startTcpConnect(dnsAddr, now);
  } else if (err == ERR_INPROGRESS) {
    state = NTRIP_RESOLVING;
    stateDeadline = now + kNtripStageTimeoutMs;
  } else {
    failAttempt("resolve failed", now);
  }
}

static void pumpConnecting(uint32_t now) {
  fd_set wr, errset;
  FD_ZERO(&wr);
  FD_ZERO(&errset);
  FD_SET(ntripSock, &wr);
  FD_SET(ntripSock, &errset);
  timeval tv = {0, 0};
  int r = select(ntripSock + 1, nullptr, &wr, &errset, &tv);
  if (r < 0) {
    if (errno == EINTR) return;
    failAttempt("connect failed", now);
    return;
  }
  if (r > 0 && (FD_ISSET(ntripSock, &wr) || FD_ISSET(ntripSock, &errset))) {
    int sockErr = 0;
    socklen_t len = sizeof(sockErr);
    if (getsockopt(ntripSock, SOL_SOCKET, SO_ERROR, &sockErr, &len) < 0 ||
        sockErr != 0) {
      failAttempt("connect failed", now);
      return;
    }
    beginRequest(now);
    return;
  }
  if (timeReached(now, stateDeadline)) failAttempt("connect timeout", now);
}

static void pumpSending(uint32_t now) {
  while (requestSent < request.length()) {
    ssize_t n = send(ntripSock, request.c_str() + requestSent,
                     request.length() - requestSent, MSG_DONTWAIT);
    if (n > 0) {
      requestSent += (size_t)n;
    } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      break;
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      failAttempt("send failed", now);
      return;
    }
  }
  if (requestSent >= request.length()) {
    state = NTRIP_HEADERS;
    stateDeadline = now + kNtripStageTimeoutMs;
  } else if (timeReached(now, stateDeadline)) {
    failAttempt("connect timeout", now);
  }
}

static void pumpHeaders(uint32_t now) {
  uint8_t buf[256];
  for (;;) {
    ssize_t n = recv(ntripSock, buf, sizeof(buf), MSG_DONTWAIT);
    if (n > 0) {
      size_t done = 0;
      bool headersDone = false;
      for (size_t i = 0; i < (size_t)n; i++) {
        char c = (char)buf[i];
        if (c == '\n') {
          headerLine.trim();
          if (headerLine.length() == 0) {
            headersDone = true;
            done = i + 1;
            break;
          }
          DBG("[NTRIP] header: %s\n", headerLine.c_str());
          headerLine = "";
        } else if (headerLine.length() < 256) {
          headerLine += c;
        }
      }
      if (headersDone) {
        state = NTRIP_STREAMING;
        connected = true;
        strlcpy(statusMsg, "connected", sizeof(statusMsg));
        DBG("[NTRIP] connected\n");
        if ((size_t)n > done) gnssUartWrite(buf + done, (size_t)n - done);
        return;
      }
    } else if (n == 0) {
      failAttempt("disconnected", now);
      return;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      break;
    } else if (errno == EINTR) {
      continue;
    } else {
      failAttempt("read failed", now);
      return;
    }
  }
  if (timeReached(now, stateDeadline)) failAttempt("header timeout", now);
}

static void pumpStream(uint32_t now) {
  uint8_t buf[512];
  for (;;) {
    ssize_t n = recv(ntripSock, buf, sizeof(buf), MSG_DONTWAIT);
    if (n > 0) {
      gnssUartWrite(buf, (size_t)n);
    } else if (n == 0) {
      failAttempt("disconnected", now);
      return;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      return;
    } else if (errno == EINTR) {
      continue;
    } else {
      failAttempt("read failed", now);
      return;
    }
  }
}

void ntripBegin() {
  ntripLoadSettings(&settings);

  if (!settings.enabled) {
    DBG("[NTRIP] disabled\n");
    return;
  }

  // The first connection attempt runs from loop() so a slow caster cannot
  // delay startup either.
  state = NTRIP_IDLE;
  attempted = false;
  connected = false;
  strlcpy(statusMsg, "connecting", sizeof(statusMsg));
}

void ntripFeedGga(const char *ggaSentence) {
  if (!settings.enabled || !connected) return;
  if (settings.ggaInterval == 0) return;

  uint32_t now = millis();
  if (now - lastGgaMs < (uint32_t)settings.ggaInterval * 1000) return;
  lastGgaMs = now;

  String line = String(ggaSentence) + "\r\n";
  ssize_t sent = send(ntripSock, line.c_str(), line.length(), MSG_DONTWAIT);
  if (sent < 0) {
    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
      failAttempt("send failed", now);
  } else if ((size_t)sent < line.length()) {
    // A partial GGA would corrupt the next line on the stream.
    failAttempt("send failed", now);
  }
}

void ntripFeed() {
  if (!settings.enabled) return;

  uint32_t now = millis();
  switch (state) {
    case NTRIP_IDLE:
      if (attempted && !timeReached(now, nextAttemptMs)) return;
      startAttempt(now);
      return;
    case NTRIP_RESOLVING:
      if (dnsDone) {
        if (dnsOk)
          startTcpConnect(dnsAddr, now);
        else
          failAttempt("resolve failed", now);
      } else if (timeReached(now, stateDeadline)) {
        failAttempt("resolve timeout", now);
      }
      return;
    case NTRIP_CONNECTING:
      pumpConnecting(now);
      return;
    case NTRIP_SENDING:
      pumpSending(now);
      return;
    case NTRIP_HEADERS:
      pumpHeaders(now);
      return;
    case NTRIP_STREAMING:
      pumpStream(now);
      return;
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
