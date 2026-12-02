// ESP32 firmware updates. One writer for both sources:
//   NET  - the gateway task downloads /v1/firmware/... (from GitHub Releases)
//   LINK - a host streams the image over the calculator link or USB
//          (FW_BEGIN / FW_DATA / FW_END), e.g. CalcChat Bridge for Mac.
// The image goes to the inactive OTA slot. It is either activated right
// away, or STAGED: downloaded and verified in the background, then
// activated only when the user chooses Install. Activation always re-checks
// the SHA-256. After activation the new firmware has OTA_CONFIRM_MS to
// prove itself; if it crashes first, the bootloader rolls back.
#pragma once

#include <Arduino.h>

namespace Ota {

enum Source : uint8_t { SRC_NONE, SRC_NET, SRC_LINK };

void begin();                    // at boot: recover a staged image, if any

bool begin(uint32_t size, const uint8_t sha256[32], Source src, String &err);
// Data must arrive in order: offset == written(). A repeated block (offset
// below written()) is accepted and ignored, so link retries are safe.
bool write(uint32_t offset, const uint8_t *data, size_t n, String &err);
// Verify. activate=true: boot it next; false: keep it staged as `version`.
bool finish(bool activate, const char *version, String &err);
void abort();

bool active();
Source source();
uint32_t size();
uint32_t written();
uint8_t percent();
uint32_t lastWriteMs();

// A verified image waiting in the inactive slot.
bool staged();
String stagedVersion();
bool activateStaged(String &err); // re-hashes the slot first

// Rollback protection: mark the running firmware good. Called after
// OTA_CONFIRM_MS of uptime and before any intentional sleep or reboot.
void confirmRunning();
bool runningUnconfirmed();
const char *runningSlot();

} // namespace Ota
