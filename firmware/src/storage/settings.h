// Persistent settings in NVS. Secrets (gateway token) are stored here, never
// compiled into the firmware image.
#pragma once

#include <Arduino.h>

namespace Settings {

void begin();

String gatewayUrl();
void setGatewayUrl(const String &url);

String token();
bool hasToken();
void setToken(const String &token);

String modelId();            // empty = gateway default
void setModelId(const String &id);

uint8_t sleepMinutes();
void setSleepMinutes(uint8_t m);

bool streaming();
void setStreaming(bool on);

// Allocates the next chat id (persisted). Never returns 0.
uint16_t allocChatId(uint16_t atLeast);

// Erase all settings and Wi-Fi profiles.
void factoryReset();

} // namespace Settings
