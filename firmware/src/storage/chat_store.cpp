#include "chat_store.h"

#include <Arduino.h>
#include <LittleFS.h>

#include <algorithm>
#include <vector>

#include "config.h"
#include "log.h"
#include "settings.h"

namespace {

std::vector<ChatInfo> index_;   // newest (highest id) first
bool mounted_ = false;

String pathM(uint16_t id) { return String("/c/") + id + ".m"; }
String pathT(uint16_t id) { return String("/c/") + id + ".t"; }

void sortIndex() {
    std::sort(index_.begin(), index_.end(),
              [](const ChatInfo &a, const ChatInfo &b) { return a.id > b.id; });
}

ChatInfo *findMut(uint16_t id) {
    for (auto &c : index_)
        if (c.id == id) return &c;
    return nullptr;
}

void setTitle(ChatInfo &c, const char *title) {
    size_t n = 0;
    for (const char *p = title; *p && n < CC_MAX_TITLE; p++) {
        char ch = *p;
        if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
        if ((uint8_t)ch < 0x20 || (uint8_t)ch > 0x7E) ch = '?';
        c.title[n++] = ch;
    }
    while (n && c.title[n - 1] == ' ') n--;
    c.title[n] = '\0';
    if (!n) strcpy(c.title, "Untitled");
}

bool writeTitle(const ChatInfo &c) {
    File f = LittleFS.open(pathT(c.id), "w");
    if (!f) return false;
    f.print(c.title);
    f.close();
    return true;
}

// Drop the oldest whole messages so the transcript is <= CHAT_FILE_KEEP.
bool compact(ChatInfo &c) {
    std::string all;
    if (!ChatStore::loadAll(c.id, all)) return false;
    size_t start = 0;
    while (all.size() - start > CHAT_FILE_KEEP) {
        size_t i = start + 1;
        while (i < all.size() && all[i] != CC_ROLE_USER && all[i] != CC_ROLE_ASSISTANT) i++;
        if (i >= all.size()) {  // a single huge message: keep its tail
            start = all.size() - CHAT_FILE_KEEP;
            break;
        }
        start = i;
    }
    String tmp = String("/c/") + c.id + ".tmp";
    File f = LittleFS.open(tmp, "w");
    if (!f) return false;
    size_t want = all.size() - start;
    bool ok = f.write((const uint8_t *)all.data() + start, want) == want;
    f.close();
    if (!ok) {
        LittleFS.remove(tmp);
        return false;
    }
    // LittleFS rename atomically replaces the target: a power cut leaves
    // either the old or the new transcript, never a partial one.
    if (!LittleFS.rename(tmp, pathM(c.id))) return false;
    c.size = want;
    LOGF("chat %u compacted to %u bytes", c.id, (unsigned)want);
    return true;
}

} // namespace

namespace ChatStore {

bool begin() {
    mounted_ = LittleFS.begin(true);
    if (!mounted_) {
        LOGF("LittleFS mount failed");
        return false;
    }
    if (!LittleFS.exists("/c")) LittleFS.mkdir("/c");

    index_.clear();
    File dir = LittleFS.open("/c");
    uint16_t maxId = 0;
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        String name = f.name();           // "<id>.m" / "<id>.t" / "<id>.tmp"
        size_t sz = f.size();
        f.close();
        if (name.endsWith(".tmp")) {      // leftover from an interrupted compaction
            LittleFS.remove(String("/c/") + name);
            continue;
        }
        if (!name.endsWith(".m")) continue;
        long id = name.substring(0, name.length() - 2).toInt();
        if (id <= 0 || id > 0xFFFF) continue;
        ChatInfo c{};
        c.id = (uint16_t)id;
        c.size = sz;
        File t = LittleFS.open(pathT(c.id), "r");
        String title = t ? t.readString() : String("Untitled");
        if (t) t.close();
        setTitle(c, title.c_str());
        index_.push_back(c);
        if (c.id > maxId) maxId = c.id;
    }
    sortIndex();
    // Make sure new ids never collide with existing files.
    if (maxId) {
        uint16_t probe = Settings::allocChatId(maxId + 1);
        (void)probe; // reserves maxId+1 or later; wasting one id is harmless
    }
    LOGF("chat store: %d chats, %u/%u bytes used", (int)index_.size(),
         (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
    return true;
}

bool mounted() { return mounted_; }
int count() { return (int)index_.size(); }
const ChatInfo *at(int i) { return (i >= 0 && i < (int)index_.size()) ? &index_[i] : nullptr; }
const ChatInfo *find(uint16_t id) { return findMut(id); }

uint16_t create(const char *title) {
    if (!mounted_) return 0;
    while ((int)index_.size() >= CHAT_MAX_CHATS) {
        remove(index_.back().id);   // oldest
    }
    uint16_t id = Settings::allocChatId(index_.empty() ? 1 : index_.front().id + 1);
    ChatInfo c{};
    c.id = id;
    setTitle(c, title);
    File f = LittleFS.open(pathM(id), "w");
    if (!f) return 0;
    f.close();
    if (!writeTitle(c)) return 0;
    index_.push_back(c);
    sortIndex();
    return id;
}

bool append(uint16_t id, uint8_t role, const char *text, size_t n) {
    ChatInfo *c = findMut(id);
    if (!c) return false;
    File f = LittleFS.open(pathM(id), "a");
    if (!f) return false;
    bool ok = f.write(role) == 1;
    // Never let message text forge role bytes.
    for (size_t i = 0; ok && i < n; i++) {
        uint8_t ch = (uint8_t)text[i];
        if (ch == '\t' || ch == '\r') ch = ' ';
        else if (ch != '\n' && (ch < 0x20 || ch > 0x7E)) ch = '?';
        ok = f.write(ch) == 1;
    }
    c->size = f.size();
    f.close();
    if (ok && c->size > CHAT_FILE_MAX) compact(*c);
    return ok;
}

int read(uint16_t id, uint32_t offset, uint8_t *buf, size_t cap, uint32_t *total) {
    ChatInfo *c = findMut(id);
    if (!c) return -1;
    File f = LittleFS.open(pathM(id), "r");
    if (!f) return -1;
    *total = f.size();
    if (offset >= *total) {
        f.close();
        return 0;
    }
    f.seek(offset);
    int n = f.read(buf, cap);
    f.close();
    return n < 0 ? -1 : n;
}

bool loadAll(uint16_t id, std::string &out) {
    File f = LittleFS.open(pathM(id), "r");
    if (!f) return false;
    out.resize(f.size());
    size_t got = f.read((uint8_t *)&out[0], out.size());
    f.close();
    out.resize(got);
    return true;
}

bool rename(uint16_t id, const char *title) {
    ChatInfo *c = findMut(id);
    if (!c) return false;
    setTitle(*c, title);
    return writeTitle(*c);
}

bool remove(uint16_t id) {
    auto it = std::find_if(index_.begin(), index_.end(),
                           [&](const ChatInfo &c) { return c.id == id; });
    if (it == index_.end()) return false;
    LittleFS.remove(pathM(id));
    LittleFS.remove(pathT(id));
    index_.erase(it);
    return true;
}

size_t fsUsed() { return mounted_ ? LittleFS.usedBytes() : 0; }
size_t fsTotal() { return mounted_ ? LittleFS.totalBytes() : 0; }

bool format() {
    index_.clear();
    LittleFS.end();
    bool ok = LittleFS.format();
    mounted_ = LittleFS.begin(true);
    if (mounted_) LittleFS.mkdir("/c");
    return ok && mounted_;
}

} // namespace ChatStore
