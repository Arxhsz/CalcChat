// Wi-Fi: saved profiles (NVS, priority order), non-blocking connection
// state machine, async scanning. ESP32-S3 radios are 2.4 GHz only.
#pragma once

#include <Arduino.h>

namespace WifiMgr {

void begin();
void loop();
void shutdown();                 // before deep sleep

uint8_t state();                 // CC_WIFI_*
bool connected();
int8_t rssi();
String ssid();
String ip();
uint32_t connectedSinceMs();     // 0 if not connected

// Profiles. Index 0 = highest priority.
int profileCount();
String profileSsid(int i);
bool forget(int i);
// Save (or move to top) and connect to it now. Password may be empty.
bool connectTo(const String &ssid, const String &password);

// Async scan.
void startScan();
uint8_t scanState();             // CC_SCAN_*
int scanCount();
String scanSsid(int i);
int8_t scanRssi(int i);
bool scanSecure(int i);

// Provisioning AP is active (reported as CC_WIFI_PROVISIONING).
void setProvisioning(bool on);

} // namespace WifiMgr
