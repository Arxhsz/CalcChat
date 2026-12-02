// Gateway client: runs HTTPS requests on a background task and streams the
// NDJSON reply into a buffer the calculator pulls from (protocol STREAM).
#pragma once

#include <Arduino.h>

#include <string>

namespace Gateway {

enum GenState : uint8_t { G_IDLE, G_RUNNING, G_DONE, G_ERROR, G_CANCELLED };

void begin();
bool configured();               // URL + token present
bool busy();

// Start a chat request. body = JSON {"messages":[...]} (model added here).
// chatId 0 = not stored (console test). Returns false if busy.
bool startChat(uint16_t chatId, std::string body);
void cancel();

// STREAM support: copies text from `offset`, sets CC_STREAM_* flags.
// For errors, returns the error message once text is exhausted.
size_t readStream(uint16_t offset, uint8_t *out, size_t cap, uint8_t *flags);
bool hasGeneration();

// When a generation has finished, hands its text to the caller once
// (for saving to the chat store). Returns false if nothing pending.
bool takeFinished(uint16_t *chatId, std::string *text, bool *cancelled, bool *error);

// Build a request body from a stored transcript (role byte format).
std::string buildChatBody(const std::string &transcript);

// Models from GET /v1/models.
void refreshModels();
bool modelsLoaded();
String modelLabels();                       // '\n'-separated
String currentModelLabel();
bool selectModelByLabel(const String &label);

// Background housekeeping (pairing polls); call from loop().
void loop();

// Setup: the ESP32 registers itself with the gateway using the name and its
// enrollment key (empty pin), or the owner's setup PIN.
void pairRegister(const String &name, const String &pin);
void pairCancel();
void pairForget();                // delete the token (unpair locally)
uint8_t pairState();              // CC_PAIR_*
uint8_t pairFlags();              // CC_PAIR_FLAG_REMOVED/BLOCKED after the owner kicked it
String pairCode();
String pairMessage();

// Network firmware update from the gateway.
void fwCheck();
void fwInstall();                 // CC_FW_AVAILABLE (download) or CC_FW_STAGED
void fwSkip();                    // stop offering the available version
bool updateReady();               // CC_FLAG_UPDATE for HELLO/PING
uint8_t fwState();                // CC_FW_*
String fwAvailable();
String fwMessage();
bool fwRebootPending();           // installed: main loop reboots

// Diagnostics.
String lastError();
uint32_t requestCount();
uint32_t lastFirstByteMs();

} // namespace Gateway
