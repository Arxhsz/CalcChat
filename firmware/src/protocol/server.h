// CalcChat protocol v1 responder (calculator = master, ESP32 = responder).
// Transports: calc build = UART1 on GPIO4/5 plus the USB port (shared with
// the text console); bench build = USB only.
#pragma once

#include <Arduino.h>

namespace ProtoServer {

void begin();
void end();                      // release pins before deep sleep
void poll();                     // call every loop()

uint32_t lastRequestMs();        // 0 = none since boot
bool helloSeen();
bool busy();                     // update or reset in progress: stay awake

struct Stats {
    uint32_t frames;
    uint32_t replays;            // duplicate requests answered from cache
    uint32_t crcErrors;
    uint32_t badFrames;
};
const Stats &stats();

} // namespace ProtoServer
