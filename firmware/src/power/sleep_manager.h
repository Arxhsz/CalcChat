// Deep sleep / wake. PROVISIONAL design — the calculator TX idle level when
// the CE is off has not been measured (docs/phase1-assessment.md §4).
//
// Wake: ext0 on GPIO4 (calculator TX). Before sleeping we read the line and
// arm the opposite level: idle-high -> wake on LOW (the app's 50 ms BREAK);
// stuck-low (calc off) -> wake on HIGH (calc UART coming up). After a wake,
// if no HELLO arrives within WAKE_HELLO_MS we sleep again (false wake).
#pragma once

#include <Arduino.h>

namespace SleepMgr {

void begin();                // call first in setup()
void loop();
void noteActivity();
void requestSleep();         // CC_SLEEP: sleep shortly after the reply is sent
void setEnabled(bool on);    // console "nosleep"
bool enabled();

const char *wakeCause();
uint32_t falseWakes();
uint32_t bootCount();

} // namespace SleepMgr
