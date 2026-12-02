#include "console.h"

#include <Arduino.h>

#include <calcchat_protocol.h>

#include "ai/gateway.h"
#include "config.h"
#include "diag/sysinfo.h"
#include "net/http_stream.h"
#include "net/provisioning.h"
#include "net/wifi_manager.h"
#include "power/sleep_manager.h"
#include "storage/chat_store.h"
#include "storage/settings.h"

#if !CC_LINK_USB

namespace {

String lineBuf;
bool aiWatching = false;
uint16_t aiShown = 0;
bool factoryArmed = false;

// Split "a b \"c d\"" into words; quotes allow spaces (SSIDs).
int splitArgs(const String &s, String *out, int max) {
    int n = 0;
    size_t i = 0;
    while (i < s.length() && n < max) {
        while (i < s.length() && s[i] == ' ') i++;
        if (i >= s.length()) break;
        String w;
        if (s[i] == '"') {
            i++;
            while (i < s.length() && s[i] != '"') w += s[i++];
            i++;
        } else {
            while (i < s.length() && s[i] != ' ') w += s[i++];
        }
        out[n++] = w;
    }
    return n;
}

void help() {
    Serial.println(
        "CalcChat console\n"
        "  status                     system info\n"
        "  wifi                       saved networks + state\n"
        "  wifi add \"<ssid>\" <pass>   save + connect (quote SSIDs with spaces)\n"
        "  wifi forget <n>            remove saved network n\n"
        "  wifi scan                  list nearby networks\n"
        "  setup                      start phone setup hotspot\n"
        "  gw                         gateway settings\n"
        "  gw url <https://...>       set gateway URL\n"
        "  gw token <token>           set device token (not echoed back)\n"
        "  gw models                  fetch model list\n"
        "  ai <prompt>                ask the AI directly (not saved)\n"
        "  chats                      list stored chats\n"
        "  nosleep | sleep            disable sleep / sleep now\n"
        "  factory                    erase settings, Wi-Fi and chats\n"
        "  reboot");
}

void showWifi() {
    Serial.printf("state: %u  ssid: %s  rssi: %d  ip: %s\n", WifiMgr::state(),
                  WifiMgr::ssid().c_str(), WifiMgr::rssi(), WifiMgr::ip().c_str());
    for (int i = 0; i < WifiMgr::profileCount(); i++)
        Serial.printf("  %d: %s\n", i, WifiMgr::profileSsid(i).c_str());
    if (!WifiMgr::profileCount()) Serial.println("  (no saved networks)");
}

void command(const String &raw) {
    String line = raw;
    line.trim();
    if (!line.length()) return;
    String a[4];
    int n = splitArgs(line, a, 4);
    String cmd = a[0];

    if (cmd != "factory") factoryArmed = false;

    if (cmd == "help" || cmd == "?") {
        help();
    } else if (cmd == "status") {
        std::string s;
        Sysinfo::build(s);
        Serial.print(s.c_str());
    } else if (cmd == "wifi" && n == 1) {
        showWifi();
    } else if (cmd == "wifi" && a[1] == "add" && n >= 3) {
        Serial.println(WifiMgr::connectTo(a[2], n >= 4 ? a[3] : "") ? "connecting..." : "invalid ssid/password");
    } else if (cmd == "wifi" && a[1] == "forget" && n == 3) {
        Serial.println(WifiMgr::forget(a[2].toInt()) ? "forgotten" : "no such network");
    } else if (cmd == "wifi" && a[1] == "scan") {
        WifiMgr::startScan();
        uint32_t t = millis();
        while (WifiMgr::scanState() == CC_SCAN_RUNNING && millis() - t < 10000) {
            WifiMgr::loop();
            delay(50);
        }
        for (int i = 0; i < WifiMgr::scanCount(); i++)
            Serial.printf("  %4d dBm  %s  %s\n", WifiMgr::scanRssi(i),
                          WifiMgr::scanSecure(i) ? "WPA " : "open", WifiMgr::scanSsid(i).c_str());
        if (!WifiMgr::scanCount()) Serial.println("  no networks (2.4 GHz only)");
    } else if (cmd == "setup") {
        Provision::start();
        Serial.printf("join %s / %s, open %s\n", Provision::apSsid().c_str(),
                      Provision::apPassword().c_str(), Provision::url().c_str());
    } else if (cmd == "gw" && n == 1) {
        Serial.printf("url: %s\ntoken: %s\nmodel: %s\nlast error: %s\n",
                      Settings::gatewayUrl().c_str(), Settings::hasToken() ? "set" : "not set",
                      Gateway::currentModelLabel().c_str(), Gateway::lastError().c_str());
    } else if (cmd == "gw" && a[1] == "url" && n == 3) {
        if (!parseGatewayUrl(a[2].c_str()).valid) Serial.println("invalid URL");
        else { Settings::setGatewayUrl(a[2]); Serial.println("saved"); }
    } else if (cmd == "gw" && a[1] == "token" && n == 3) {
        if (a[2].length() < 16) Serial.println("token too short");
        else { Settings::setToken(a[2]); Serial.println("token saved"); }
    } else if (cmd == "gw" && a[1] == "models") {
        Gateway::refreshModels();
        Serial.println("fetching... run 'gw' in a few seconds");
    } else if (cmd == "ai") {
        String prompt = line.substring(2);
        prompt.trim();
        if (!prompt.length()) { Serial.println("usage: ai <prompt>"); return; }
        std::string tr;
        tr += (char)CC_ROLE_USER;
        tr += prompt.c_str();
        if (!Gateway::startChat(0, Gateway::buildChatBody(tr))) {
            Serial.println("busy");
            return;
        }
        aiWatching = true;
        aiShown = 0;
    } else if (cmd == "chats") {
        for (int i = 0; i < ChatStore::count(); i++) {
            const ChatInfo *c = ChatStore::at(i);
            Serial.printf("  %5u  %6lu B  %s\n", c->id, (unsigned long)c->size, c->title);
        }
        if (!ChatStore::count()) Serial.println("  (none)");
    } else if (cmd == "nosleep") {
        SleepMgr::setEnabled(!SleepMgr::enabled());
        Serial.printf("sleep %s\n", SleepMgr::enabled() ? "enabled" : "disabled");
    } else if (cmd == "sleep") {
        SleepMgr::setEnabled(true);
        SleepMgr::requestSleep();
    } else if (cmd == "factory") {
        if (!factoryArmed) {
            factoryArmed = true;
            Serial.println("erases ALL settings, Wi-Fi and chats. type 'factory' again to confirm");
        } else {
            Settings::factoryReset();
            ChatStore::format();
            Serial.println("erased; rebooting");
            delay(200);
            ESP.restart();
        }
    } else if (cmd == "reboot") {
        ESP.restart();
    } else {
        Serial.println("unknown command (type help)");
    }
}

} // namespace

namespace Console {

void begin() {
    Serial.println("\nCalcChat " FW_VERSION " - type 'help'");
}

void loop() {
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r') continue;
        if (c == '\n') {
            command(lineBuf);
            lineBuf = "";
        } else if (lineBuf.length() < 300) {
            lineBuf += c;
        }
    }

    // Print streamed AI text for the "ai" command.
    if (aiWatching) {
        uint8_t buf[128];
        uint8_t flags;
        size_t n = Gateway::readStream(aiShown, buf, sizeof buf, &flags);
        if (n) {
            Serial.write(buf, n);
            aiShown += n;
        }
        if ((flags & CC_STREAM_DONE) && n < sizeof buf) {
            Serial.println(flags & CC_STREAM_ERROR ? "  [error]" : "\n[done]");
            aiWatching = false;
        }
    }
}

} // namespace Console

#else

namespace Console {
void begin() {}
void loop() {}
}

#endif
