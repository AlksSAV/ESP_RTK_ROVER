#pragma once

// NTRIP client - fetches RTCM3 corrections from a caster and feeds them to
// the GNSS receiver. Runs alongside the BLE/Wi-Fi bridge: the phone can still
// push corrections, but the rover no longer depends on it for RTK.
//
// Settings (caster host, port, mountpoint, credentials) are stored in NVS and
// edited from the dashboard. GGA is sent to the caster for VRS mountpoints and
// for casters that require it.

#include <Arduino.h>

struct NtripSettings {
  bool enabled;           // master switch
  char host[64];          // caster hostname or IP
  uint16_t port;          // caster port (usually 2101)
  char mountpoint[64];    // mountpoint name (e.g. "RTCM3")
  char username[32];      // NTRIP username (can be empty)
  char password[32];      // NTRIP password
  uint16_t ggaInterval;   // seconds between GGA uploads (0 = never)
};

// Load settings from NVS, or return defaults if not configured.
void ntripLoadSettings(NtripSettings *out);

// Save settings to NVS.
void ntripSaveSettings(const NtripSettings *settings);

// Wi-Fi STA credentials - stored in the same NVS namespace.
void ntripLoadWifiSta(char *ssid, size_t ssidMax, char *pass, size_t passMax);
void ntripSaveWifiSta(const char *ssid, const char *pass);

// Start the NTRIP client. Call from setup() after Wi-Fi STA is up.
void ntripBegin();

// Feed a GGA sentence to the caster (called at the configured interval).
void ntripFeedGga(const char *ggaSentence);

// Pump the NTRIP client state machine. Call from loop().
void ntripFeed();

// True when connected and receiving RTCM.
bool ntripActive();

// Short status string for the dashboard.
const char *ntripStatus();