#include "sysinfo.h"

#include <Arduino.h>

#include "ai/gateway.h"
#include "config.h"
#include "net/http_stream.h"
#include "net/wifi_manager.h"
#include "ota/ota.h"
#include "power/sleep_manager.h"
#include "protocol/server.h"
#include "storage/chat_store.h"
#include "storage/settings.h"

namespace Sysinfo {

void build(std::string &out) {
    char line[64];
    auto add = [&](const char *k, const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        int n = snprintf(line, sizeof line, "%s\t", k);
        vsnprintf(line + n, sizeof line - n, fmt, ap);
        va_end(ap);
        out += line;
        out += '\n';
    };

    out.clear();
    add("Firmware", "%s (%s%s)", FW_VERSION, Ota::runningSlot(),
        Ota::runningUnconfirmed() ? ", trial" : "");
    if (Settings::calcApp().length()) add("Calc app", "%s", Settings::calcApp().c_str());
    add("Chip", "%s rev %u", ESP.getChipModel(), (unsigned)ESP.getChipRevision());
    add("Flash", "%u KB", (unsigned)(ESP.getFlashChipSize() / 1024));
    add("PSRAM", "%s", psramFound() ? (String(ESP.getPsramSize() / 1024) + " KB").c_str() : "none/disabled");
    add("Free heap", "%u KB (min %u)", (unsigned)(ESP.getFreeHeap() / 1024),
        (unsigned)(ESP.getMinFreeHeap() / 1024));
    add("App", "%u/%u KB", (unsigned)(ESP.getSketchSize() / 1024),
        (unsigned)((ESP.getSketchSize() + ESP.getFreeSketchSpace()) / 1024));
    add("Storage", "%u/%u KB", (unsigned)(ChatStore::fsUsed() / 1024),
        (unsigned)(ChatStore::fsTotal() / 1024));
    add("Chats", "%d/%d", ChatStore::count(), CHAT_MAX_CHATS);
    add("Uptime", "%lus", (unsigned long)(millis() / 1000));
    add("Wake", "%s", SleepMgr::wakeCause());
    add("Boots/false", "%lu/%lu", (unsigned long)SleepMgr::bootCount(),
        (unsigned long)SleepMgr::falseWakes());

    if (WifiMgr::connected()) {
        add("Wi-Fi", "%s", WifiMgr::ssid().c_str());
        add("RSSI", "%d dBm", WifiMgr::rssi());
        add("IP", "%s", WifiMgr::ip().c_str());
    } else {
        add("Wi-Fi", "not connected");
    }

    GatewayUrl g = parseGatewayUrl(Settings::gatewayUrl().c_str());
    add("Gateway", "%s", g.valid ? g.host.c_str() : "not set");
    add("Paired", "%s", Settings::hasToken() ? (Settings::deviceName().length() ?
        Settings::deviceName().c_str() : "yes") : "no");
    add("Device ID", "%.12s", Settings::deviceId().c_str());
    add("AI model", "%s", Gateway::modelsLoaded() ? Gateway::currentModelLabel().c_str() : "-");
    add("AI requests", "%lu", (unsigned long)Gateway::requestCount());
    if (Gateway::lastError().length()) add("Last error", "%s", Gateway::lastError().c_str());

    const ProtoServer::Stats &s = ProtoServer::stats();
    add("Frames/replay", "%lu/%lu", (unsigned long)s.frames, (unsigned long)s.replays);
    add("CRC errors", "%lu", (unsigned long)s.crcErrors);
}

} // namespace Sysinfo
