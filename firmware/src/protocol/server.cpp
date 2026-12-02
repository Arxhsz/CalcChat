#include "server.h"

#include <frame.h>
#include <payload.h>

#include "ai/gateway.h"
#include "config.h"
#include "diag/sysinfo.h"
#include "log.h"
#include "net/provisioning.h"
#include "net/wifi_manager.h"
#include "pins.h"
#include "power/sleep_manager.h"
#include "storage/chat_store.h"
#include "storage/settings.h"

namespace {

Stream *port = nullptr;
frame_parser_t parser;
uint8_t out[CC_MAX_FRAME];
uint16_t outLen = 0;
uint8_t resp[CC_MAX_PAYLOAD];
uint8_t lastSeq = 0, lastType = 0;
bool haveLast = false;
uint32_t lastReq = 0;
bool hello = false;
ProtoServer::Stats st{};

void error(pw_t *w, uint8_t *rtype, uint8_t code, const char *msg) {
    *rtype = CC_ERROR;
    w->len = 0;
    w->overflow = false;
    pw_u8(w, code);
    pw_text(w, msg);
}

void handle(uint8_t type, const uint8_t *pl, uint16_t len, uint8_t *rtype, pw_t *w) {
    pr_t r;
    pr_init(&r, pl, len);
    *rtype = CC_RESPONSE(type);

    switch (type) {
    case CC_HELLO: {
        uint8_t proto = pr_u8(&r);
        if (proto != CC_PROTO_VERSION) {
            error(w, rtype, CC_ERR_VERSION, "Protocol version mismatch. Update the app.");
            break;
        }
        hello = true;
        pw_u8(w, CC_PROTO_VERSION);
        pw_u8(w, FW_VERSION_MAJOR);
        pw_u8(w, FW_VERSION_MINOR);
        pw_u8(w, FW_VERSION_PATCH);
        pw_u16(w, CC_CAP_WIFI | CC_CAP_CHAT_STORE | CC_CAP_STREAMING | CC_CAP_PROVISION);
        pw_u8(w, WifiMgr::state());
        LOGF("calc: HELLO");
        break;
    }

    case CC_PING:
        pw_u8(w, WifiMgr::state());
        pw_u8(w, Gateway::busy() ? 1 : 0);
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

    case CC_NET_PROVISION: {
        uint8_t action = pr_u8(&r);
        if (action == 1) Provision::start();
        else if (action == 0) Provision::stop();
        pw_u8(w, Provision::active());
        pw_str(w, Provision::apSsid().c_str());
        pw_str(w, Provision::apPassword().c_str());
        pw_str(w, Provision::url().c_str());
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
        if (!WifiMgr::connected()) {
            error(w, rtype, CC_ERR_NO_WIFI, "Wi-Fi not connected. Open Networks.");
            break;
        }
        if (!Gateway::configured()) {
            error(w, rtype, CC_ERR_AI, "Gateway not set up. Use Networks > Phone.");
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
        LOGF("calc: PROMPT chat %u (%u chars)", chatId, n);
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

    default:
        error(w, rtype, CC_ERR_UNKNOWN_TYPE, "Unknown request.");
        break;
    }

    if (w->overflow) error(w, rtype, CC_ERR_BAD_PAYLOAD, "Reply too large.");
}

void onFrame() {
    uint8_t type = FRAME_TYPE(&parser);
    uint8_t seq = FRAME_SEQ(&parser);
    st.frames++;
    lastReq = millis();
    SleepMgr::noteActivity();

    // Calculator retry of the previous request: resend the cached reply so
    // non-idempotent requests (PROMPT, DELETE) are not executed twice.
    if (haveLast && type != CC_HELLO && seq == lastSeq && type == lastType) {
        st.replays++;
        port->write(out, outLen);
        return;
    }

    pw_t w;
    uint8_t rtype;
    pw_init(&w, resp, sizeof resp);
    handle(type, FRAME_PAYLOAD(&parser), FRAME_LEN(&parser), &rtype, &w);
    outLen = frame_encode(out, rtype, seq, resp, w.len);
    lastSeq = seq;
    lastType = type;
    haveLast = true;
    port->write(out, outLen);
}

} // namespace

namespace ProtoServer {

void begin() {
#if CC_LINK_USB
    port = &Serial;   // bench: protocol over the USB CDC port
#else
    Serial1.setRxBufferSize(CALC_RX_BUFFER);
    Serial1.begin(CALC_BAUD, SERIAL_8N1, PIN_CALC_RX, PIN_CALC_TX);
    port = &Serial1;
#endif
    frame_parser_reset(&parser);
    parser.crc_errors = 0;
}

void end() {
#if !CC_LINK_USB
    Serial1.flush();
    Serial1.end();
    // Float our TX so it cannot back-power the calculator's UART pin.
    pinMode(PIN_CALC_TX, INPUT);
#endif
}

void poll() {
    // Bounded work per call so Wi-Fi and the web server keep running.
    for (int budget = 0; budget < 1024 && port->available() > 0; budget++) {
        int b = port->read();
        if (b < 0) break;
        if (frame_parser_feed(&parser, (uint8_t)b)) {
            onFrame();
            frame_parser_reset(&parser);
        }
    }
    st.crcErrors = parser.crc_errors;
}

uint32_t lastRequestMs() { return lastReq; }
bool helloSeen() { return hello; }
const Stats &stats() { return st; }

} // namespace ProtoServer
