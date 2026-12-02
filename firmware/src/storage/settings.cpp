#include "settings.h"

#include <Preferences.h>
#include <nvs_flash.h>

#include <esp_random.h>

#include "config.h"

namespace {
Preferences prefs;
}

namespace Settings {

void begin() {
    prefs.begin("calcchat", false);
}

String gatewayUrl() {
    String u = prefs.getString("gw_url", "");
    return u.length() ? u : String(CC_DEFAULT_GW_URL);
}

String deviceId() {
    String id = prefs.getString("dev_id", "");
    if (id.length() == 32) return id;
    char buf[33];
    for (int i = 0; i < 4; i++) snprintf(buf + i * 8, 9, "%08lx", (unsigned long)esp_random());
    id = buf;
    prefs.putString("dev_id", id);
    return id;
}
void setGatewayUrl(const String &url) { prefs.putString("gw_url", url); }

String deviceName() { return prefs.getString("dev_name", ""); }
void setDeviceName(const String &n) { prefs.putString("dev_name", n); }

String token() { return prefs.getString("gw_token", ""); }
bool hasToken() { return prefs.getString("gw_token", "").length() >= 16; }
void setToken(const String &t) { prefs.putString("gw_token", t); }

String modelId() { return prefs.getString("model", ""); }
void setModelId(const String &id) { prefs.putString("model", id); }

uint8_t sleepMinutes() {
    uint8_t m = prefs.getUChar("sleep_min", SLEEP_DEFAULT_MIN);
    return m ? m : SLEEP_DEFAULT_MIN;
}
void setSleepMinutes(uint8_t m) { prefs.putUChar("sleep_min", m ? m : SLEEP_DEFAULT_MIN); }

bool streaming() { return prefs.getBool("stream", true); }
void setStreaming(bool on) { prefs.putBool("stream", on); }

uint16_t allocChatId(uint16_t atLeast) {
    uint16_t id = prefs.getUShort("next_chat", 1);
    if (id < atLeast) id = atLeast;
    if (id == 0 || id == 0xFFFF) id = 1;  // wrap (65k chats) — ids stay unique per store
    prefs.putUShort("next_chat", (uint16_t)(id + 1));
    return id;
}

void factoryReset() {
    prefs.end();
    nvs_flash_erase();
    nvs_flash_init();
    prefs.begin("calcchat", false);
}

} // namespace Settings
