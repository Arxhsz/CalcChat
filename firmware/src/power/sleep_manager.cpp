#include "sleep_manager.h"

#include <driver/rtc_io.h>
#include <esp_sleep.h>

#include "ai/gateway.h"
#include "config.h"
#include "log.h"
#include "ota/ota.h"
#include "net/wifi_manager.h"
#include "pins.h"
#include "protocol/server.h"
#include "storage/settings.h"

namespace {

RTC_DATA_ATTR uint32_t rtcBoots = 0;
RTC_DATA_ATTR uint32_t rtcFalseWakes = 0;

esp_sleep_wakeup_cause_t cause = ESP_SLEEP_WAKEUP_UNDEFINED;
bool enabled_ = !CC_NO_SLEEP;
uint32_t lastActivity = 0;
uint32_t sleepAt = 0;        // 0 = not requested

void goToSleep(const char *why) {
    LOGF("sleep: %s", why);
    Gateway::cancel();
    Ota::confirmRunning();      // reaching a planned sleep means this build works
    WifiMgr::shutdown();
    ProtoServer::end();

    gpio_num_t rx = (gpio_num_t)PIN_CALC_RX;
    pinMode(PIN_CALC_RX, INPUT);
    delay(2);
    int level = digitalRead(PIN_CALC_RX);

    rtc_gpio_init(rx);
    rtc_gpio_set_direction(rx, RTC_GPIO_MODE_INPUT_ONLY);
    if (level) {
        // Line idles high: wake on the calculator's BREAK (low).
        rtc_gpio_pulldown_dis(rx);
        rtc_gpio_pullup_en(rx);
        esp_sleep_enable_ext0_wakeup(rx, 0);
    } else {
        // Line held low (calculator off?): wake when it goes high.
        rtc_gpio_pullup_dis(rx);
        rtc_gpio_pulldown_en(rx);
        esp_sleep_enable_ext0_wakeup(rx, 1);
    }
    LOGF("sleep: wake armed on %s", level ? "LOW" : "HIGH");
    Serial.flush();
    delay(20);
    esp_deep_sleep_start();
}

} // namespace

namespace SleepMgr {

void begin() {
    rtcBoots++;
    cause = esp_sleep_get_wakeup_cause();
    // Return the wake pin to normal GPIO use.
    rtc_gpio_deinit((gpio_num_t)PIN_CALC_RX);
    lastActivity = millis();
}

void loop() {
    if (!enabled_) return;
    uint32_t now = millis();

    if (sleepAt && (int32_t)(now - sleepAt) >= 0) {
        rtcFalseWakes = 0;
        goToSleep("calculator asked (SLEEP)");
    }

    // Woken by the wake pin but the calculator never said HELLO.
    if (cause == ESP_SLEEP_WAKEUP_EXT0 && !ProtoServer::helloSeen() && now > WAKE_HELLO_MS) {
        rtcFalseWakes++;
        goToSleep("no HELLO after wake (false wake)");
    }

    // Idle: no requests for the configured time.
    uint32_t idleMs = (uint32_t)Settings::sleepMinutes() * 60000UL;
    if (now - lastActivity > idleMs && !Gateway::busy() && !ProtoServer::busy() &&
        Gateway::pairState() != CC_PAIR_WAITING && Gateway::fwState() != CC_FW_DOWNLOADING) {
        goToSleep("idle timeout");
    }
}

void noteActivity() { lastActivity = millis(); }

void requestSleep() {
    if (!enabled_) return;
    sleepAt = millis() + 100;   // let the reply frame leave the UART first
    if (!sleepAt) sleepAt = 1;
}

void setEnabled(bool on) {
    enabled_ = on;
    lastActivity = millis();
}
bool enabled() { return enabled_; }

const char *wakeCause() {
    switch (cause) {
    case ESP_SLEEP_WAKEUP_EXT0: return "calculator pin";
    case ESP_SLEEP_WAKEUP_TIMER: return "timer";
    case ESP_SLEEP_WAKEUP_UNDEFINED: return "power-on/reset";
    default: return "other";
    }
}
uint32_t falseWakes() { return rtcFalseWakes; }
uint32_t bootCount() { return rtcBoots; }

} // namespace SleepMgr
