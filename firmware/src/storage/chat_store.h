// Chat history on LittleFS. Each chat is /c/<id>.m (transcript in the
// protocol's flat format: role byte + text per message) and /c/<id>.t (title).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

#include <calcchat_protocol.h>

struct ChatInfo {
    uint16_t id;
    char title[CC_MAX_TITLE + 1];
    uint32_t size;
};

namespace ChatStore {

bool begin();                       // mount (format on first use) + index
int count();
const ChatInfo *at(int i);          // newest first
const ChatInfo *find(uint16_t id);

uint16_t create(const char *title); // evicts the oldest beyond the limit; 0 on failure
bool append(uint16_t id, uint8_t role, const char *text, size_t n);
// Reads up to cap bytes from offset. Returns bytes read or -1; *total = size.
int read(uint16_t id, uint32_t offset, uint8_t *buf, size_t cap, uint32_t *total);
bool loadAll(uint16_t id, std::string &out);
bool rename(uint16_t id, const char *title);
bool remove(uint16_t id);

size_t fsUsed();
size_t fsTotal();
bool mounted();
bool format();                      // erase all chats

} // namespace ChatStore
