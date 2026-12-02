// USB serial console for bench setup and diagnostics (calc build only).
// The USB port is shared with protocol frames (ProtoServer); bytes outside
// frames arrive here through feed().
#pragma once

namespace Console {
void begin();
void loop();
void feed(char c);
}
