// ESP32-S3 SuperMini pin use. PRELIMINARY: see docs/phase1-assessment.md.
#pragma once

// Calculator UART. GPIO4 and GPIO5 are RTC-capable and not strapping pins.
// GPIO4 (ESP RX) doubles as the deep-sleep wake input.
#define PIN_CALC_RX   4   // <- CE UART TX
#define PIN_CALC_TX   5   // -> CE UART RX
