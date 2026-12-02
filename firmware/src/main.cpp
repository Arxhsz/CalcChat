// CalcChat ESP32-S3 firmware.
// Copyright (c) 2026 Arxhsz. MIT License.
//
// Loop (core 1): calculator protocol, Wi-Fi, console, sleep.
// Gateway task (core 0): HTTPS requests to the AI gateway.
#include <Arduino.h>

#include "ai/gateway.h"
#include "config.h"
#include "diag/console.h"
#include "log.h"
#include "ota/ota.h"
#include "net/wifi_manager.h"
#include "power/sleep_manager.h"
#include "protocol/server.h"
#include "storage/chat_store.h"
#include "storage/settings.h"

namespace {

bool wasConnected = false;

// Save finished replies to the chat they belong to.
void commitFinished() {
    uint16_t chatId;
    std::string text;
    bool cancelled, error;
    if (!Gateway::takeFinished(&chatId, &text, &cancelled, &error)) return;
    if (!chatId) return;                 // console test: not stored
    if (text.empty() && !cancelled) return;
    if (cancelled) text += " [stopped]";
    if (!ChatStore::append(chatId, CC_ROLE_ASSISTANT, text.data(), text.size()))
        LOGF("chat %u: could not save reply", chatId);
    else
        LOGF("chat %u: saved reply (%u chars%s)", chatId, (unsigned)text.size(),
             error ? ", ended with error" : "");
}

} // namespace

void setup() {
    SleepMgr::begin();
    Serial.begin(115200);
#if !CC_LINK_USB
    // Give a USB host a moment to attach so boot logs are visible.
    for (int i = 0; i < 20 && !Serial; i++) delay(50);
#endif
    LOGF("CalcChat %s, wake: %s", FW_VERSION, SleepMgr::wakeCause());

    Settings::begin();
    Ota::begin();
    ChatStore::begin();
    WifiMgr::begin();
    Gateway::begin();
    ProtoServer::begin();
    Console::begin();
}

void loop() {
    ProtoServer::poll();
    WifiMgr::loop();
    Gateway::loop();
    ProtoServer::poll();
    commitFinished();

    // Rollback guard: a new image that runs this long is kept.
    if (millis() > OTA_CONFIRM_MS) Ota::confirmRunning();
    if (Gateway::fwRebootPending()) {
        LOGF("rebooting into the new firmware");
        delay(200);
        ESP.restart();
    }

    bool conn = WifiMgr::connected();
    if (conn && !wasConnected && Gateway::configured()) Gateway::refreshModels();
    wasConnected = conn;

    Console::loop();
    SleepMgr::loop();
    delay(1);
}
