// ESP32-S3 SuperMini pin use. PRELIMINARY: see docs/phase1-assessment.md.
#pragma once

// Calculator UART. GPIO4 and GPIO5 are RTC-capable and not strapping pins.
// GPIO4 (ESP RX) doubles as the deep-sleep wake input.
#define PIN_CALC_RX   4   // <- CE UART TX
#define PIN_CALC_TX   5   // -> CE UART RX

// TI-84 Plus SE build: the 2.5 mm link port instead of the UART.
// Tip and ring, both open-drain. TIP is also the deep-sleep wake input,
// because the SE app wakes the ESP32 by holding TIP low for 50 ms.
#define PIN_CALC_TIP  4
#define PIN_CALC_RING 5
