// Logging to the USB console. Disabled in bench mode, where USB carries
// the calculator protocol instead, and silenced while a host app (CalcChat
// Bridge) is talking protocol frames over USB.
#pragma once

#include <Arduino.h>
#include "config.h"

namespace Log {
extern volatile bool quiet;
}

#if CC_LINK_USB
#define LOGF(...) do { } while (0)
#else
#define LOGF(fmt, ...) do { if (!Log::quiet) \
    Serial.printf("[%7lu] " fmt "\n", (unsigned long)millis(), ##__VA_ARGS__); } while (0)
#endif
