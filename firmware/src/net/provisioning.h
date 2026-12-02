// Setup hotspot: WPA2 AP "CALC-XXXX" with a random password and a small web
// page at http://192.168.4.1 to pick a network and enter the gateway token.
#pragma once

#include <Arduino.h>

namespace Provision {

void start();
void stop();
void loop();
bool active();
String apSsid();
String apPassword();
String url();

} // namespace Provision
