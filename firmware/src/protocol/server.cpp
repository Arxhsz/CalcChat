#include "server.h"

#include <frame.h>
#include <payload.h>

#include "ai/gateway.h"
#include "config.h"
#include "diag/console.h"
#include "diag/sysinfo.h"
#include "log.h"
#include "net/wifi_manager.h"
#include "ota/ota.h"
#include "pins.h"
#include "power/sleep_manager.h"
#include "storage/chat_store.h"
#include "storage/settings.h"
#if CC_LINK_TILINK
#include "protocol/tilink.h"
#endif

namespace Log {
volatile bool quiet = false;
}

namespace {

// One protocol endpoint. The calculator link is one; in calculator builds
// the USB port is a second one, shared with the text console: bytes that
// are not part of a frame go to the console.
struct Link {
    Stream *port = nullptr;
    bool usbTap = false;          // USB shared with the console
    frame_parser_t parser;
    uint32_t frameStart = 0;
    uint8_t out[CC_MAX_FRAME];
    uint16_t outLen = 0;
    uint8_t lastSeq = 0, lastType = 0;
    bool haveLast = false;
};

#if CC_LINK_USB
Link links[1];
constexpr int LINK_COUNT = 1;
#else
Link links[2];                    // [0] calculator UART, [1] USB tap
constexpr int LINK_COUNT = 2;
#endif

uint8_t resp[CC_MAX_PAYLOAD];
uint32_t lastReq = 0;
bool hello = false;
ProtoServer::Stats st{};

// Work that must happen after the reply has left the port.
uint32_t resetAt = 0;             // factory reset
uint32_t rebootAt = 0;            // after a verified link upload

void error(pw_t *w, uint8_t *rtype, uint8_t code, const char *msg) {
    *rtype = CC_ERROR;
    w->len = 0;
    w->overflow = false;
    pw_u8(w, code);
    pw_text(w, msg);
}

void putFwStatus(pw_t *w) {
    uint8_t state = Gateway::fwState();
    uint8_t pct = 0;
    String msg = Gateway::fwMessage();
    if (Ota::active()) {
        state = CC_FW_DOWNLOADING;
        pct = Ota::percent();
        if (Ota::source() == Ota::SRC_LINK) msg = "Receiving update over the link...";
    } else if (rebootAt) {
        state = CC_FW_READY;
        pct = 100;
        msg = "Installed. Restarting...";
    }
    pw_u8(w, state);
    pw_u8(w, pct);
    pw_str(w, FW_VERSION);
    pw_str(w, Gateway::fwAvailable().c_str());
    pw_str(w, msg.c_str());
}

void handle(Link &link, uint8_t type, const uint8_t *pl, uint16_t len, uint8_t *rtype, pw_t *w) {
    pr_t r;
    pr_init(&r, pl, len);
    *rtype = CC_RESPONSE(type);

    switch (type) {
    case CC_HELLO: {
        uint8_t proto = pr_u8(&r);
        uint8_t model = pr_u8(&r);
        if (proto != CC_PROTO_VERSION) {
            error(w, rtype, CC_ERR_VERSION, "Protocol version mismatch. Update the app.");
            break;
        }
        hello = true;
        if (model == CC_MODEL_CE || model == CC_MODEL_SE) {
            char ver[16];
            pr_str(&r, ver, sizeof ver);
            if (!r.err && ver[0])
                Settings::setCalcApp(String(model == CC_MODEL_CE ? "CE " : "SE ") + ver);
        }
        // A host app speaking frames over USB: keep log text off that port.
        if (link.usbTap && model == CC_MODEL_HOST) Log::quiet = true;
        pw_u8(w, CC_PROTO_VERSION);
        pw_u8(w, FW_VERSION_MAJOR);
        pw_u8(w, FW_VERSION_MINOR);
        pw_u8(w, FW_VERSION_PATCH);
        pw_u16(w, CC_CAP_WIFI | CC_CAP_CHAT_STORE | CC_CAP_STREAMING | CC_CAP_OTA |
                      CC_CAP_PAIRING | CC_CAP_FACTORY_RESET);
        pw_u8(w, WifiMgr::state());
        pw_u8(w, Gateway::updateReady() ? CC_FLAG_UPDATE : 0);
        LOGF("%s: HELLO (model %u)", link.usbTap ? "usb" : "calc", model);
        break;
    }

    case CC_PING:
        pw_u8(w, WifiMgr::state());
        pw_u8(w, Gateway::busy() ? 1 : 0);
        pw_u8(w, Gateway::updateReady() ? CC_FLAG_UPDATE : 0);
        break;

    case CC_SLEEP:
        SleepMgr::requestSleep();
        break;

    case CC_SYSINFO: {
        std::string s;
        Sysinfo::build(s);
        if (s.size() > CC_MAX_PAYLOAD) s.resize(CC_MAX_PAYLOAD);
        pw_bytes(w, s.data(), (uint16_t)s.size());
        break;
    }

    case CC_FACTORY_RESET: {
        uint16_t n;
        const uint8_t *word = pr_rest(&r, &n);
        if (n != 5 || memcmp(word, "ERASE", 5) != 0) {
            error(w, rtype, CC_ERR_BAD_PAYLOAD, "Confirmation word missing.");
            break;
        }
        resetAt = millis() + 300;
        if (!resetAt) resetAt = 1;
        LOGF("factory reset requested");
        break;
    }

    case CC_NET_STATUS:
        pw_u8(w, WifiMgr::state());
        pw_u8(w, (uint8_t)WifiMgr::rssi());
        pw_str(w, WifiMgr::ssid().c_str());
        pw_str(w, WifiMgr::ip().c_str());
        break;

    case CC_NET_SCAN: {
        uint8_t start = pr_u8(&r);
        if (start) WifiMgr::startScan();
        uint8_t s = WifiMgr::scanState();
        pw_u8(w, s);
        if (s != CC_SCAN_DONE) {
            pw_u8(w, 0);
            break;
        }
        // Fit as many as the payload allows.
        int n = WifiMgr::scanCount();
        uint16_t countAt = w->len;
        pw_u8(w, 0);
        uint8_t written = 0;
        for (int i = 0; i < n; i++) {
            String ssid = WifiMgr::scanSsid(i);
            if (w->len + 3 + ssid.length() > CC_MAX_PAYLOAD) break;
            pw_u8(w, (uint8_t)WifiMgr::scanRssi(i));
            pw_u8(w, WifiMgr::scanSecure(i));
            pw_lstr(w, ssid.c_str());
            written++;
        }
        w->buf[countAt] = written;
        break;
    }

    case CC_NET_SAVED: {
        int n = WifiMgr::profileCount();
        pw_u8(w, (uint8_t)n);
        for (int i = 0; i < n; i++) {
            pw_u8(w, (uint8_t)i);
            pw_u8(w, (uint8_t)(i + 1));
            pw_lstr(w, WifiMgr::profileSsid(i).c_str());
        }
        break;
    }

    case CC_NET_FORGET: {
        uint8_t idx = pr_u8(&r);
        if (r.err || !WifiMgr::forget(idx)) error(w, rtype, CC_ERR_NOT_FOUND, "No such network.");
        break;
    }

    case CC_NET_CONNECT: {
        char ssid[CC_MAX_SSID + 1], pass[CC_MAX_WIFI_PASS + 1];
        pr_lstr(&r, ssid, sizeof ssid);
        pr_lstr(&r, pass, sizeof pass);
        if (r.err || !ssid[0] || !WifiMgr::connectTo(ssid, pass))
            error(w, rtype, CC_ERR_BAD_PAYLOAD, "Bad network request.");
        memset(pass, 0, sizeof pass);
        break;
    }

    case CC_PAIR: {
        uint8_t action = pr_u8(&r);
        if (action == CC_PAIR_ACT_START) {
            error(w, rtype, CC_ERR_BAD_PAYLOAD, "Pairing codes are retired. Set up from the calculator.");
            break;
        } else if (action == CC_PAIR_ACT_CANCEL) {
            Gateway::pairCancel();
        } else if (action == CC_PAIR_ACT_FORGET) {
            Gateway::pairForget();
        } else if (action == CC_PAIR_ACT_REGISTER) {
            char name[CC_MAX_TITLE + 1], pin[16];
            pr_lstr(&r, name, sizeof name);
            pr_lstr(&r, pin, sizeof pin);
            // An empty PIN means "use this ESP32's enrollment key".
            bool pin_ok = strlen(pin) == CC_SETUP_PIN_LEN ||
                          (!pin[0] && Settings::hasEnrollKey());
            if (r.err || !name[0] || !pin_ok) {
                bool need_pin = !r.err && name[0] && !pin[0];
                memset(pin, 0, sizeof pin);
                error(w, rtype, CC_ERR_BAD_PAYLOAD, need_pin
                      ? "This ESP32 has no server key. Enter the setup PIN."
                      : "Need a name for this calculator.");
                break;
            }
            if (!WifiMgr::connected()) {
                memset(pin, 0, sizeof pin);
                error(w, rtype, CC_ERR_NO_WIFI, "Connect to Wi-Fi first.");
                break;
            }
            Gateway::pairRegister(name, pin);
            memset(pin, 0, sizeof pin);
        }
        pw_u8(w, Gateway::pairState());
        pw_str(w, Gateway::pairCode().c_str());
        pw_str(w, Settings::deviceName().c_str());
        pw_str(w, Gateway::pairMessage().c_str());
        pw_u8(w, (Settings::hasEnrollKey() ? CC_PAIR_FLAG_KEY : 0) | Gateway::pairFlags());
        break;
    }

    case CC_CHAT_LIST: {
        uint8_t page = pr_u8(&r);
        int total = ChatStore::count();
        int first = page * CC_CHAT_PAGE_SIZE;
        int count = total > first ? total - first : 0;
        if (count > CC_CHAT_PAGE_SIZE) count = CC_CHAT_PAGE_SIZE;
        pw_u8(w, (uint8_t)total);
        pw_u8(w, page);
        pw_u8(w, (uint8_t)count);
        for (int i = 0; i < count; i++) {
            const ChatInfo *c = ChatStore::at(first + i);
            pw_u16(w, c->id);
            pw_lstr(w, c->title);
        }
        break;
    }

    case CC_CHAT_READ: {
        uint16_t id = pr_u16(&r);
        uint16_t off = pr_u16(&r);
        uint8_t buf[CC_CHUNK_SIZE];
        uint32_t total = 0;
        int n = r.err ? -1 : ChatStore::read(id, off, buf, sizeof buf, &total);
        if (n < 0) {
            error(w, rtype, CC_ERR_NOT_FOUND, "Chat not found.");
            break;
        }
        // Protocol offsets are u16: expose at most the last 64 KB (files are
        // compacted far below that).
        pw_u16(w, (uint16_t)(total > 0xFFFF ? 0xFFFF : total));
        pw_u16(w, off);
        pw_bytes(w, buf, (uint16_t)n);
        break;
    }

    case CC_CHAT_RENAME: {
        uint16_t id = pr_u16(&r);
        char title[CC_MAX_TITLE + 1];
        pr_lstr(&r, title, sizeof title);
        if (r.err || !ChatStore::rename(id, title)) error(w, rtype, CC_ERR_NOT_FOUND, "Chat not found.");
        break;
    }

    case CC_CHAT_DELETE: {
        uint16_t id = pr_u16(&r);
        if (r.err || !ChatStore::remove(id)) error(w, rtype, CC_ERR_NOT_FOUND, "Chat not found.");
        break;
    }

    case CC_PROMPT: {
        uint16_t chatId = pr_u16(&r);
        uint16_t n;
        const uint8_t *text = pr_rest(&r, &n);
        if (r.err || n == 0 || n > CC_MAX_PROMPT) {
            error(w, rtype, CC_ERR_BAD_PAYLOAD, "Bad prompt.");
            break;
        }
        if (Gateway::busy()) {
            error(w, rtype, CC_ERR_BUSY, "Still answering.");
            break;
        }
        // A background download (state stays AVAILABLE) yields to chats;
        // an install the user started does not.
        if (Ota::source() == Ota::SRC_LINK || Gateway::fwState() == CC_FW_READY ||
            Gateway::fwState() == CC_FW_DOWNLOADING) {
            error(w, rtype, CC_ERR_BUSY, "Updating firmware. Try again after.");
            break;
        }
        if (!WifiMgr::connected()) {
            error(w, rtype, CC_ERR_NO_WIFI, "Wi-Fi not connected. Open Networks.");
            break;
        }
        if (!Gateway::configured()) {
            error(w, rtype, CC_ERR_NOT_PAIRED, "Not set up with the server.");
            break;
        }
        std::string prompt((const char *)text, n);

        if (!chatId || !ChatStore::find(chatId)) {
            std::string title = prompt.substr(0, 24);
            chatId = ChatStore::create(title.c_str());
            if (!chatId) {
                error(w, rtype, CC_ERR_STORAGE, "Could not save chat.");
                break;
            }
        }
        if (!ChatStore::append(chatId, CC_ROLE_USER, prompt.data(), prompt.size())) {
            error(w, rtype, CC_ERR_STORAGE, "Could not save chat.");
            break;
        }
        std::string transcript;
        ChatStore::loadAll(chatId, transcript);
        Gateway::startChat(chatId, Gateway::buildChatBody(transcript));
        pw_u16(w, chatId);
        LOGF("PROMPT chat %u (%u chars)", chatId, n);
        break;
    }

    case CC_STREAM: {
        uint16_t off = pr_u16(&r);
        uint8_t buf[CC_CHUNK_SIZE];
        uint8_t flags = 0;
        size_t n = Gateway::readStream(off, buf, sizeof buf, &flags);
        pw_u8(w, flags);
        pw_u16(w, off);
        pw_bytes(w, buf, (uint16_t)n);
        break;
    }

    case CC_CANCEL:
        Gateway::cancel();
        break;

    case CC_SETTING_GET:
    case CC_SETTING_SET: {
        uint8_t key = pr_u8(&r);
        uint16_t n;
        const uint8_t *val = pr_rest(&r, &n);
        String v;
        for (uint16_t i = 0; i < n && i < 32; i++) v += (char)val[i];

        if (type == CC_SETTING_SET) {
            if (key == CC_SET_MODEL) {
                if (!Gateway::selectModelByLabel(v)) {
                    error(w, rtype, CC_ERR_BAD_PAYLOAD, "Unknown model.");
                    break;
                }
            } else if (key == CC_SET_SLEEP_MIN) {
                long m = v.toInt();
                if (m < 1 || m > 120) {
                    error(w, rtype, CC_ERR_BAD_PAYLOAD, "Sleep must be 1-120 min.");
                    break;
                }
                Settings::setSleepMinutes((uint8_t)m);
            } else if (key == CC_SET_STREAMING) {
                Settings::setStreaming(v == "1");
            } else {
                error(w, rtype, CC_ERR_BAD_PAYLOAD, "Unknown setting.");
                break;
            }
        }

        pw_u8(w, key);
        switch (key) {
        case CC_SET_MODEL: pw_text(w, Gateway::currentModelLabel().c_str()); break;
        case CC_SET_MODEL_OPTIONS: pw_text(w, Gateway::modelLabels().c_str()); break;
        case CC_SET_SLEEP_MIN: pw_text(w, String(Settings::sleepMinutes()).c_str()); break;
        case CC_SET_STREAMING: pw_text(w, Settings::streaming() ? "1" : "0"); break;
        default: error(w, rtype, CC_ERR_BAD_PAYLOAD, "Unknown setting."); break;
        }
        break;
    }

    case CC_FW_STATUS: {
        uint8_t action = pr_u8(&r);
        if (action == CC_FW_ACT_SKIP) {
            Gateway::fwSkip();
        } else if (action == CC_FW_ACT_CHECK || action == CC_FW_ACT_INSTALL) {
            if (Ota::active()) {
                error(w, rtype, CC_ERR_BUSY, "An update is already running.");
                break;
            }
            if (!WifiMgr::connected()) {
                error(w, rtype, CC_ERR_NO_WIFI, "Connect to Wi-Fi first.");
                break;
            }
            if (!Gateway::configured()) {
                error(w, rtype, CC_ERR_NOT_PAIRED, "Set up this calculator first.");
                break;
            }
            if (action == CC_FW_ACT_CHECK) Gateway::fwCheck();
            else if (Gateway::fwState() == CC_FW_AVAILABLE || Gateway::fwState() == CC_FW_STAGED)
                Gateway::fwInstall();
            else {
                error(w, rtype, CC_ERR_UPDATE, "Check for updates first.");
                break;
            }
        }
        putFwStatus(w);
        break;
    }

    case CC_FW_BEGIN: {
        uint32_t size = pr_u32(&r);
        uint16_t n;
        const uint8_t *sha = pr_rest(&r, &n);
        String err;
        if (r.err || n != 32) {
            error(w, rtype, CC_ERR_BAD_PAYLOAD, "Need size and SHA-256.");
            break;
        }
        if (Gateway::fwState() == CC_FW_DOWNLOADING || Gateway::busy()) {
            error(w, rtype, CC_ERR_BUSY, "Busy. Try again shortly.");
            break;
        }
        if (!Ota::begin(size, sha, Ota::SRC_LINK, err)) error(w, rtype, CC_ERR_UPDATE, err.c_str());
        break;
    }

    case CC_FW_DATA: {
        uint32_t off = pr_u32(&r);
        uint16_t n;
        const uint8_t *data = pr_rest(&r, &n);
        String err;
        if (r.err || n == 0 || n > CC_FW_BLOCK) {
            error(w, rtype, CC_ERR_BAD_PAYLOAD, "Bad block.");
            break;
        }
        if (Ota::source() != Ota::SRC_LINK) {
            error(w, rtype, CC_ERR_UPDATE, "No link upload in progress.");
            break;
        }
        if (!Ota::write(off, data, n, err)) {
            error(w, rtype, CC_ERR_UPDATE, err.c_str());
            break;
        }
        pw_u32(w, Ota::written());
        break;
    }

    case CC_FW_END: {
        String err;
        if (Ota::source() != Ota::SRC_LINK) {
            error(w, rtype, CC_ERR_UPDATE, "No link upload in progress.");
            break;
        }
        if (!Ota::finish(true, nullptr, err)) {
            error(w, rtype, CC_ERR_UPDATE, err.c_str());
            break;
        }
        rebootAt = millis() + 500;
        if (!rebootAt) rebootAt = 1;
        break;
    }

    case CC_FW_ABORT:
        if (Ota::source() == Ota::SRC_LINK) Ota::abort();
        break;

    default:
        error(w, rtype, CC_ERR_UNKNOWN_TYPE, "Unknown request.");
        break;
    }

    if (w->overflow) error(w, rtype, CC_ERR_BAD_PAYLOAD, "Reply too large.");
}

void onFrame(Link &link) {
    frame_parser_t &p = link.parser;
    uint8_t type = FRAME_TYPE(&p);
    uint8_t seq = FRAME_SEQ(&p);
    st.frames++;
    lastReq = millis();
    SleepMgr::noteActivity();

    // Retry of the previous request on this link: resend the cached reply
    // so non-idempotent requests (PROMPT, DELETE, FW_DATA) run once.
    if (link.haveLast && type != CC_HELLO && seq == link.lastSeq && type == link.lastType) {
        st.replays++;
        link.port->write(link.out, link.outLen);
        return;
    }

    pw_t w;
    uint8_t rtype;
    pw_init(&w, resp, sizeof resp);
    handle(link, type, FRAME_PAYLOAD(&p), FRAME_LEN(&p), &rtype, &w);
    link.outLen = frame_encode(link.out, rtype, seq, resp, w.len);
    link.lastSeq = seq;
    link.lastType = type;
    link.haveLast = true;
    link.port->write(link.out, link.outLen);
}

void pollLink(Link &link) {
    // Bounded work per call so Wi-Fi and the gateway keep running.
    for (int budget = 0; budget < 1024 && link.port->available() > 0; budget++) {
        int b = link.port->read();
        if (b < 0) break;
        frame_parser_t &p = link.parser;

        if (link.usbTap) {
            // Between frames, anything but SOF is console text.
            if (p.pos == 0 && b != CC_SOF) {
                Console::feed((char)b);
                continue;
            }
            if (p.pos == 0) link.frameStart = millis();
        }
        if (frame_parser_feed(&p, (uint8_t)b)) {
            onFrame(link);
            frame_parser_reset(&p);
        }
    }
    // A stray SOF typed at the console must not swallow it forever.
    if (link.usbTap && link.parser.pos && millis() - link.frameStart > 500)
        frame_parser_reset(&link.parser);
}

void initLink(Link &link, Stream *port, bool usbTap) {
    link.port = port;
    link.usbTap = usbTap;
    frame_parser_reset(&link.parser);
    link.parser.crc_errors = 0;
}

} // namespace

namespace ProtoServer {

#if CC_LINK_TILINK
TiLinkStream tilink;
#endif

void begin() {
#if CC_LINK_TILINK
    tilink.begin(PIN_CALC_TIP, PIN_CALC_RING);
    initLink(links[0], &tilink, false);
    initLink(links[1], &Serial, true);
#elif CC_LINK_USB
    initLink(links[0], &Serial, false);   // bench: protocol only on USB
#else
    Serial1.setRxBufferSize(CALC_RX_BUFFER);
    Serial1.begin(CALC_BAUD, SERIAL_8N1, PIN_CALC_RX, PIN_CALC_TX);
    initLink(links[0], &Serial1, false);
    initLink(links[1], &Serial, true);
#endif
}

void end() {
#if CC_LINK_TILINK
    tilink.end();
#elif !CC_LINK_USB
    Serial1.flush();
    Serial1.end();
    // Float our TX so it cannot back-power the calculator's UART pin.
    pinMode(PIN_CALC_TX, INPUT);
#endif
}

void poll() {
    uint16_t crc = 0;
    for (int i = 0; i < LINK_COUNT; i++) {
        pollLink(links[i]);
        crc += links[i].parser.crc_errors;
    }
    st.crcErrors = crc;

    // A link upload that went quiet (host unplugged): free the slot.
    if (Ota::source() == Ota::SRC_LINK && millis() - Ota::lastWriteMs() > OTA_LINK_IDLE_MS) {
        LOGF("ota: link upload timed out");
        Ota::abort();
    }

    uint32_t now = millis();
    if (resetAt && (int32_t)(now - resetAt) >= 0) {
        resetAt = 0;
        Ota::confirmRunning();
        Settings::factoryReset();
        ChatStore::format();
        LOGF("factory reset done; rebooting");
        delay(50);
        ESP.restart();
    }
    if (rebootAt && (int32_t)(now - rebootAt) >= 0) {
        rebootAt = 0;
        LOGF("rebooting into the new firmware");
        delay(50);
        ESP.restart();
    }
}

uint32_t lastRequestMs() { return lastReq; }
bool helloSeen() { return hello; }
const Stats &stats() { return st; }
bool busy() { return Ota::active() || resetAt || rebootAt; }

} // namespace ProtoServer
