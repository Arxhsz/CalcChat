// ESP32 firmware updates. One writer for both sources:
//   NET  - the gateway task downloads /v1/firmware/... (FW_STATUS install)
//   LINK - a host streams the image over the calculator link or USB
//          (FW_BEGIN / FW_DATA / FW_END), e.g. CalcChat Bridge for Mac.
// The image goes to the inactive OTA slot and is activated only if its
// SHA-256 matches. The new firmware then has OTA_CONFIRM_MS to prove itself;
// if it crashes before that, the bootloader rolls back to the old slot.
#pragma once

#include <Arduino.h>

namespace Ota {

enum Source : uint8_t { SRC_NONE, SRC_NET, SRC_LINK };

bool begin(uint32_t size, const uint8_t sha256[32], Source src, String &err);
// Data must arrive in order: offset == written(). A repeated block (offset
// below written()) is accepted and ignored, so link retries are safe.
bool write(uint32_t offset, const uint8_t *data, size_t n, String &err);
bool finish(String &err);        // verify + set boot slot; caller reboots
void abort();

bool active();
Source source();
uint32_t size();
uint32_t written();
uint8_t percent();
uint32_t lastWriteMs();

// Rollback protection: mark the running firmware good. Called after
// OTA_CONFIRM_MS of uptime and before any intentional sleep or reboot.
void confirmRunning();
bool runningUnconfirmed();
const char *runningSlot();

} // namespace Ota
