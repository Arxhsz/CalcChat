// Persistent settings in NVS. Secrets (gateway token) are stored here, never
// compiled into the firmware image.
#pragma once

#include <Arduino.h>

namespace Settings {

void begin();

// Stored URL, or the build's CC_DEFAULT_GW_URL when none is stored.
String gatewayUrl();
void setGatewayUrl(const String &url);

// Random 128-bit id (32 hex chars), created on first boot. Identifies this
// ESP32 to the gateway when pairing. Erased by factory reset.
String deviceId();

// Name given on the dashboard when this device was approved.
String deviceName();
void setDeviceName(const String &name);

String token();
bool hasToken();
void setToken(const String &token);

String modelId();            // empty = gateway default
void setModelId(const String &id);

uint8_t sleepMinutes();
void setSleepMinutes(uint8_t m);

bool streaming();
void setStreaming(bool on);

// The calculator app last seen in HELLO, e.g. "CE 0.2.2" (for System Info
// and the Mac app's update check).
String calcApp();
void setCalcApp(const String &app);

// Firmware version the user chose to skip ("" = none).
String fwSkip();
void setFwSkip(const String &version);

// Allocates the next chat id (persisted). Never returns 0.
uint16_t allocChatId(uint16_t atLeast);

// Gateway enrollment key (64 hex) that lets this ESP32 register with just a
// name. Copied from the build (CC_ENROLL_KEY, own builds only) into its own
// NVS namespace on boot, and kept through factory reset and OTA updates to
// public images. Empty if this board was never flashed with an own build.
String enrollKey();
bool hasEnrollKey();

// Erase all settings, Wi-Fi profiles, pairing and chats (keeps the
// enrollment key, which belongs to the hardware, not the user).
void factoryReset();

} // namespace Settings
