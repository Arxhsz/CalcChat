// Logging to the USB console. Disabled in bench mode, where USB carries
// the calculator protocol instead.
#pragma once

#include <Arduino.h>
#include "config.h"

#if CC_LINK_USB
#define LOGF(...) do { } while (0)
#else
#define LOGF(fmt, ...) Serial.printf("[%7lu] " fmt "\n", (unsigned long)millis(), ##__VA_ARGS__)
#endif
