#include "gateway.h"

#include <ArduinoJson.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>

#include <memory>
#include <vector>

#include <calcchat_protocol.h>

#include "config.h"
#include "log.h"
#include "net/ca_roots.h"
#include "net/http_stream.h"
#include "net/wifi_manager.h"
#include "ota/ota.h"
#include "storage/settings.h"

namespace {

using Gateway::GenState;
using Gateway::G_IDLE;
using Gateway::G_RUNNING;
using Gateway::G_DONE;
using Gateway::G_ERROR;
using Gateway::G_CANCELLED;

enum CmdType : uint8_t { CMD_CHAT, CMD_MODELS, CMD_PAIR_START, CMD_PAIR_POLL, CMD_FW_CHECK, CMD_FW_INSTALL, CMD_FW_STAGE, CMD_PAIR_REGISTER };

struct Cmd {
    CmdType type;
    uint16_t chatId;
    std::string *body;   // owned by the task once queued
};

struct Model {
    String id, label;
};

QueueHandle_t queue;
SemaphoreHandle_t lock;
TaskHandle_t task;

// Generation state (guarded by `lock`).
char text[CC_MAX_RESPONSE];
uint16_t textLen = 0;
volatile GenState state = G_IDLE;
bool truncated = false;
bool exists = false;
bool finishedPending = false;
uint16_t genChatId = 0;
char errMsg[100] = "";
volatile bool cancelReq = false;

std::vector<Model> models;
String defaultModel;
bool modelsOk = false;

// Pairing (written by the task, read by the loop; short strings under lock).
volatile uint8_t pairSt = CC_PAIR_NONE;
String pairCode_, pairMsg_, pairSecret_;
String regName_, regPin_;
uint32_t pairStartMs = 0, pairPollMs = 0;
volatile bool pairPollQueued = false;

// Firmware update.
volatile uint8_t fwSt = CC_FW_IDLE;
String fwAvail_, fwMsg_, fwPath_;
uint32_t fwSize_ = 0;
uint8_t fwSha_[32];
volatile bool fwReboot = false;
volatile bool fwQueued = false;      // a check/download is queued or running
volatile bool fwSilent = false;      // automatic check: do not report failures
volatile bool stageCancel = false;   // a chat started: stop the background download
uint32_t fwLastCheck = 0;            // 0 = never
uint32_t lastChatMs = 0;

String lastErr;
uint32_t requests = 0;
uint32_t firstByteMs = 0;

struct Lock {
    Lock() { xSemaphoreTake(lock, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(lock); }
};

void setError(const char *msg) {
    Lock l;
    strncpy(errMsg, msg, sizeof errMsg - 1);
    errMsg[sizeof errMsg - 1] = '\0';
    state = G_ERROR;
    finishedPending = true;
    lastErr = msg;
}

void appendText(const std::string &t) {
    Lock l;
    size_t room = sizeof text - textLen;
    size_t n = t.size() < room ? t.size() : room;
    memcpy(text + textLen, t.data(), n);
    textLen += n;
    if (n < t.size()) truncated = true;
}

// --- HTTP over (TLS) socket --------------------------------------------------

struct Conn {
    std::unique_ptr<NetworkClient> plain;
    std::unique_ptr<NetworkClientSecure> secure;
    Client *c = nullptr;
};

bool openConn(const GatewayUrl &g, Conn &conn, String &err) {
    if (g.tls) {
        conn.secure.reset(new NetworkClientSecure());
        conn.secure->setCACert(CA_ROOTS_PEM);
        conn.secure->setHandshakeTimeout(GW_CONNECT_MS / 1000);
        if (!conn.secure->connect(g.host.c_str(), g.port, GW_CONNECT_MS)) {
            char buf[64];
            int e = conn.secure->lastError(buf, sizeof buf);
            err = String("TLS connect failed") + (e ? String(": ") + buf : String(""));
            return false;
        }
        conn.c = conn.secure.get();
    } else {
        conn.plain.reset(new NetworkClient());
        if (!conn.plain->connect(g.host.c_str(), g.port, GW_CONNECT_MS)) {
            err = "Connect failed";
            return false;
        }
        conn.c = conn.plain.get();
    }
    return true;
}

// Sends the request and parses the response head. Leftover body bytes from
// the head read are returned in `rest`.
bool request(Conn &conn, const GatewayUrl &g, const char *method, const char *path,
             const std::string *body, HttpHead &head, std::string &rest, String &err,
             bool auth = true) {
    String token = auth ? Settings::token() : String("");
    String req;
    req.reserve(256);
    req += method;
    req += ' ';
    req += g.prefix.c_str();
    req += path;
    req += " HTTP/1.1\r\nHost: ";
    req += g.host.c_str();
    req += "\r\nUser-Agent: CalcChat-ESP32/" FW_VERSION "\r\nAccept: application/x-ndjson, application/json, application/octet-stream\r\n";
    if (token.length()) req += "Authorization: Bearer " + token + "\r\n";
    req += "Connection: close\r\n";
    if (body) {
        req += "Content-Type: application/json\r\nContent-Length: ";
        req += String((unsigned)body->size());
        req += "\r\n";
    }
    req += "\r\n";
    token = "";

    if (conn.c->write((const uint8_t *)req.c_str(), req.length()) != req.length() ||
        (body && conn.c->write((const uint8_t *)body->data(), body->size()) != body->size())) {
        err = "Send failed";
        return false;
    }

    uint32_t start = millis();
    uint8_t buf[256];
    while (!head.done()) {
        if (cancelReq) {
            err = "cancelled";
            return false;
        }
        int avail = conn.c->available();
        if (avail > 0) {
            int n = conn.c->read(buf, avail < (int)sizeof buf ? avail : sizeof buf);
            if (n <= 0) continue;
            size_t used = head.feed(buf, n);
            if (head.error()) {
                err = "Bad HTTP response";
                return false;
            }
            if (head.done()) rest.assign((const char *)buf + used, n - used);
        } else if (!conn.c->connected()) {
            err = "Connection closed";
            return false;
        } else if (millis() - start > GW_FIRST_BYTE_MS) {
            err = "Gateway timed out";
            return false;
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    firstByteMs = millis() - start;
    return true;
}

// Streams the body through chunked decoding + line splitting.
template <typename F>
bool readBody(Conn &conn, HttpHead &head, const std::string &rest, F &&onLine, String &err) {
    ChunkedDecoder dec;
    LineSplitter lines(2048);
    long remaining = head.contentLength();
    bool ok = true;

    auto consume = [&](const uint8_t *p, size_t n) {
        auto toLines = [&](const uint8_t *q, size_t k) { lines.feed(q, k, onLine); };
        if (head.chunked()) dec.feed(p, n, toLines);
        else toLines(p, n);
    };

    if (!rest.empty()) consume((const uint8_t *)rest.data(), rest.size());
    if (remaining >= 0) remaining -= (long)rest.size();

    uint32_t lastData = millis();
    uint8_t buf[512];
    for (;;) {
        if (cancelReq) { err = "cancelled"; ok = false; break; }
        if (head.chunked() && (dec.done() || dec.error())) {
            if (dec.error()) { err = "Bad chunked stream"; ok = false; }
            break;
        }
        if (!head.chunked() && remaining == 0) break;
        int avail = conn.c->available();
        if (avail > 0) {
            int n = conn.c->read(buf, avail < (int)sizeof buf ? avail : sizeof buf);
            if (n > 0) {
                consume(buf, n);
                if (remaining > 0) remaining -= n;
                lastData = millis();
            }
        } else if (!conn.c->connected()) {
            break;   // server closed: end of body (Connection: close)
        } else if (millis() - lastData > GW_IDLE_MS) {
            err = "Gateway stopped responding";
            ok = false;
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    lines.finish(onLine);
    return ok;
}

String errorFromLine(const std::string &line, int status) {
    JsonDocument doc;
    if (deserializeJson(doc, line) == DeserializationError::Ok && doc["type"] == "error") {
        const char *m = doc["message"] | "";
        if (*m) return String(m).substring(0, 90);
    }
    return String("Gateway error HTTP ") + status;
}

// --- task --------------------------------------------------------------------

void runModels();

void runChat(uint16_t chatId, std::string *body) {
    requests++;
    GatewayUrl g = parseGatewayUrl(Settings::gatewayUrl().c_str());
    if (!g.valid || !Settings::hasToken()) {
        setError(Settings::hasToken() ? "Gateway URL not set." :
                 "Not paired. Open Settings > Pair calculator.");
        return;
    }
    if (!WifiMgr::connected()) {
        setError("Wi-Fi not connected.");
        return;
    }

    Conn conn;
    String err;
    if (!openConn(g, conn, err)) {
        setError(err.c_str());
        return;
    }
    HttpHead head;
    std::string rest;
    if (!request(conn, g, "POST", "/v1/chat", body, head, rest, err)) {
        conn.c->stop();
        if (cancelReq) {
            Lock l;
            state = G_CANCELLED;
            finishedPending = true;
        } else {
            setError(err.c_str());
        }
        return;
    }
    LOGF("gateway: HTTP %d after %lu ms", head.status(), (unsigned long)firstByteMs);

    String gwError;
    bool done = false;
    auto onLine = [&](const std::string &line) {
        if (head.status() != 200) {
            if (!gwError.length()) gwError = errorFromLine(line, head.status());
            return;
        }
        JsonDocument doc;
        if (deserializeJson(doc, line) != DeserializationError::Ok) return;
        const char *type = doc["type"] | "";
        if (!strcmp(type, "delta")) {
            std::string t = doc["text"] | "";
            asciiClean(t);
            appendText(t);
        } else if (!strcmp(type, "done")) {
            done = true;
            if (doc["finish"] == "length") {
                Lock l;
                truncated = true;
            }
        } else if (!strcmp(type, "error")) {
            gwError = String((const char *)(doc["message"] | "AI error.")).substring(0, 90);
        }
    };

    bool ok = readBody(conn, head, rest, onLine, err);
    conn.c->stop();

    if (cancelReq) {
        Lock l;
        state = G_CANCELLED;
        finishedPending = true;
    } else if (gwError.length()) {
        setError(gwError.c_str());
    } else if (head.status() != 200) {
        setError((String("Gateway error HTTP ") + head.status()).c_str());
    } else if (!ok && !done) {
        setError(err.c_str());
    } else {
        Lock l;
        state = G_DONE;
        finishedPending = true;
        lastErr = "";
    }
    (void)chatId;
}

void runModels() {
    GatewayUrl g = parseGatewayUrl(Settings::gatewayUrl().c_str());
    if (!g.valid || !Settings::hasToken() || !WifiMgr::connected()) return;
    Conn conn;
    String err;
    if (!openConn(g, conn, err)) {
        lastErr = err;
        LOGF("models: %s", err.c_str());
        return;
    }
    HttpHead head;
    std::string rest, bodyText;
    if (!request(conn, g, "GET", "/v1/models", nullptr, head, rest, err)) {
        conn.c->stop();
        lastErr = err;
        return;
    }
    readBody(conn, head, rest, [&](const std::string &line) {
        if (bodyText.size() < 4096) bodyText += line;
    }, err);
    conn.c->stop();
    if (head.status() != 200) {
        lastErr = errorFromLine(bodyText, head.status());
        LOGF("models: %s", lastErr.c_str());
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, bodyText) != DeserializationError::Ok) return;
    std::vector<Model> list;
    for (JsonObject m : doc["models"].as<JsonArray>()) {
        Model x;
        x.id = (const char *)(m["id"] | "");
        x.label = (const char *)(m["label"] | "");
        if (x.id.length()) list.push_back(x);
    }
    Lock l;
    models = list;
    defaultModel = (const char *)(doc["default"] | "");
    modelsOk = true;
    LOGF("models: %u available, default %s", (unsigned)models.size(), defaultModel.c_str());
}


// --- small JSON calls ---------------------------------------------------------

// One request with a JSON (or empty) body and a JSON reply of at most 4 KB.
bool jsonCall(const char *method, const char *path, const std::string *body, bool auth,
              JsonDocument &out, int &status, String &err) {
    GatewayUrl g = parseGatewayUrl(Settings::gatewayUrl().c_str());
    if (!g.valid) { err = "Gateway URL not set."; return false; }
    if (!WifiMgr::connected()) { err = "Wi-Fi not connected."; return false; }
    Conn conn;
    if (!openConn(g, conn, err)) return false;
    HttpHead head;
    std::string rest, text;
    if (!request(conn, g, method, path, body, head, rest, err, auth)) {
        conn.c->stop();
        return false;
    }
    readBody(conn, head, rest, [&](const std::string &line) {
        if (text.size() < 4096) text += line;
    }, err);
    conn.c->stop();
    status = head.status();
    if (deserializeJson(out, text) != DeserializationError::Ok) {
        err = String("Gateway error HTTP ") + status;
        return false;
    }
    if (status != 200) {
        err = String((const char *)(out["message"] | "Gateway error.")).substring(0, 90);
        return false;
    }
    return true;
}

void setPair(uint8_t st, const String &msg) {
    Lock l;
    pairSt = st;
    pairMsg_ = msg;
}

void runPairStart() {
    JsonDocument req, res;
    req["device_id"] = Settings::deviceId();
    req["model"] = "esp32-s3";
    req["firmware"] = FW_VERSION;
    std::string body;
    serializeJson(req, body);
    int status = 0;
    String err;
    if (!jsonCall("POST", "/v1/pair/start", &body, false, res, status, err)) {
        setPair(CC_PAIR_FAILED, err);
        return;
    }
    Lock l;
    pairCode_ = (const char *)(res["code"] | "");
    pairSecret_ = (const char *)(res["poll_secret"] | "");
    pairStartMs = pairPollMs = millis();
    pairSt = pairCode_.length() ? CC_PAIR_WAITING : CC_PAIR_FAILED;
    pairMsg_ = pairCode_.length() ? "Approve this code on the dashboard." : "Gateway sent no code.";
}

void runPairRegister() {
    JsonDocument req, res;
    {
        Lock l;
        req["name"] = regName_;
        req["pin"] = regPin_;
        regPin_ = "";            // never kept after the request
    }
    req["device_id"] = Settings::deviceId();
    req["model"] = "esp32-s3";
    req["firmware"] = FW_VERSION;
    std::string body;
    serializeJson(req, body);
    int status = 0;
    String err;
    bool ok = jsonCall("POST", "/v1/pair/register", &body, false, res, status, err);
    std::fill(body.begin(), body.end(), '\0');
    if (!ok) {
        setPair(CC_PAIR_FAILED, err);
        return;
    }
    const char *tok = res["token"] | "";
    if (strlen(tok) < 16) { setPair(CC_PAIR_FAILED, "Gateway sent a bad token."); return; }
    Settings::setToken(tok);
    Settings::setDeviceName((const char *)(res["name"] | ""));
    setPair(CC_PAIR_PAIRED, "Paired.");
    LOGF("pair: registered as '%s'", Settings::deviceName().c_str());
    runModels();
}

void runPairPoll() {
    pairPollQueued = false;
    if (pairSt != CC_PAIR_WAITING) return;
    JsonDocument req, res;
    req["device_id"] = Settings::deviceId();
    req["poll_secret"] = pairSecret_;
    std::string body;
    serializeJson(req, body);
    int status = 0;
    String err;
    if (!jsonCall("POST", "/v1/pair/poll", &body, false, res, status, err)) {
        if (status == 404 || status == 410) setPair(CC_PAIR_FAILED, "Code expired. Start again.");
        return;   // transient: next poll retries
    }
    const char *st = res["status"] | "";
    if (!strcmp(st, "approved")) {
        const char *tok = res["token"] | "";
        if (strlen(tok) < 16) { setPair(CC_PAIR_FAILED, "Gateway sent a bad token."); return; }
        Settings::setToken(tok);
        Settings::setDeviceName((const char *)(res["name"] | ""));
        {
            Lock l;
            pairSecret_ = "";
            pairCode_ = "";
        }
        setPair(CC_PAIR_PAIRED, "Paired.");
        LOGF("pair: approved as '%s'", Settings::deviceName().c_str());
        runModels();
    } else if (!strcmp(st, "denied")) {
        setPair(CC_PAIR_FAILED, "Pairing was denied on the dashboard.");
    } else if (!strcmp(st, "expired")) {
        setPair(CC_PAIR_FAILED, "Code expired. Start again.");
    }
}

// --- firmware -----------------------------------------------------------------

int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parseSha(const char *hex, uint8_t out[32]) {
    if (strlen(hex) != 64) return false;
    for (int i = 0; i < 32; i++) {
        int a = hexval(hex[2 * i]), b = hexval(hex[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}

// "1.2.3" > "1.2.10"? Compare numerically per field.
int cmpVersion(const char *a, const char *b) {
    for (;;) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a != '.' && *b != '.') return 0;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
}

void setFw(uint8_t st, const String &msg) {
    Lock l;
    fwSt = st;
    fwMsg_ = msg;
}

void runFwCheck() {
    JsonDocument res;
    int status = 0;
    String err;
    fwLastCheck = millis();
    bool silent = fwSilent;
    fwSilent = false;
    if (!jsonCall("GET", "/v1/firmware/latest?variant=" FW_VARIANT, nullptr, true, res, status, err)) {
        // An automatic check never turns the menu red: keep the old state.
        if (silent) {
            Lock l;
            if (fwSt == CC_FW_CHECKING) fwSt = Ota::staged() ? CC_FW_STAGED : CC_FW_IDLE;
            return;
        }
        setFw(CC_FW_FAILED, status == 404 ? String("No firmware published yet.") : err);
        return;
    }
    const char *ver = res["version"] | "";
    const char *sha = res["sha256"] | "";
    const char *path = res["path"] | "";
    uint32_t size = res["size"] | 0;
    uint8_t digest[32];
    if (!*ver || !*path || !size || !parseSha(sha, digest)) {
        setFw(CC_FW_FAILED, "Bad firmware manifest.");
        return;
    }
    Lock l;
    fwAvail_ = ver;
    fwPath_ = path;
    fwSize_ = size;
    memcpy(fwSha_, digest, 32);
    if (cmpVersion(ver, FW_VERSION) > 0 && Ota::staged() && Ota::stagedVersion() == ver) {
        fwSt = CC_FW_STAGED;
        fwMsg_ = String("Version ") + ver + " is downloaded. Install when ready.";
    } else if (cmpVersion(ver, FW_VERSION) > 0) {
        fwSt = CC_FW_AVAILABLE;
        fwMsg_ = String("Version ") + ver + " is available.";
    } else {
        fwSt = CC_FW_CURRENT;
        fwMsg_ = "Up to date.";
    }
}

// Download the available image. activate=false stages it in the background
// (stops early if a chat starts); true installs it and reboots.
void runFwDownload(bool activate) {
    if (!fwPath_.length() || !fwSize_) {
        setFw(CC_FW_FAILED, "Check for updates first.");
        return;
    }
    if (Ota::active()) { setFw(CC_FW_FAILED, "Another update is running."); return; }
    GatewayUrl g = parseGatewayUrl(Settings::gatewayUrl().c_str());
    Conn conn;
    String err;
    if (!g.valid || !WifiMgr::connected()) { setFw(CC_FW_FAILED, "No Wi-Fi."); return; }
    stageCancel = false;
    if (activate) setFw(CC_FW_DOWNLOADING, "Downloading...");
    auto fail = [&](const String &e) {
        if (activate) setFw(CC_FW_FAILED, e);
        else setFw(CC_FW_AVAILABLE, String("Version ") + fwAvail_ + " is available.");
        LOGF("fw: %s", e.c_str());
    };
    if (!openConn(g, conn, err)) { fail(err); return; }
    HttpHead head;
    std::string rest;
    if (!request(conn, g, "GET", fwPath_.c_str(), nullptr, head, rest, err)) {
        conn.c->stop();
        fail(err);
        return;
    }
    if (head.status() != 200 || head.chunked() || head.contentLength() != (long)fwSize_) {
        conn.c->stop();
        fail(String("Download failed (HTTP ") + head.status() + ")");
        return;
    }
    if (!Ota::begin(fwSize_, fwSha_, Ota::SRC_NET, err)) {
        conn.c->stop();
        fail(err);
        return;
    }
    bool ok = rest.empty() || Ota::write(0, (const uint8_t *)rest.data(), rest.size(), err);
    static uint8_t buf[4096];
    uint32_t lastData = millis();
    while (ok && Ota::written() < fwSize_) {
        if (!activate && stageCancel) {
            err = "Paused for a chat; will retry later.";
            ok = false;
            break;
        }
        int avail = conn.c->available();
        if (avail > 0) {
            int n = conn.c->read(buf, avail < (int)sizeof buf ? avail : (int)sizeof buf);
            if (n > 0) {
                ok = Ota::write(Ota::written(), buf, n, err);
                lastData = millis();
            }
        } else if (!conn.c->connected()) {
            err = "Connection closed during download.";
            ok = false;
        } else if (millis() - lastData > GW_IDLE_MS) {
            err = "Download stalled.";
            ok = false;
        } else {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    conn.c->stop();
    if (!ok) {
        Ota::abort();
        fail(err);
        return;
    }
    if (!Ota::finish(activate, fwAvail_.c_str(), err)) { fail(err); return; }
    if (activate) {
        setFw(CC_FW_READY, "Installed. Restarting...");
        fwReboot = true;
    } else {
        setFw(CC_FW_STAGED, String("Version ") + fwAvail_ + " is downloaded. Install when ready.");
    }
}

void runFwInstall() {
    String err;
    if (Ota::staged() && Ota::stagedVersion() == fwAvail_) {
        if (Ota::activateStaged(err)) {
            setFw(CC_FW_READY, "Installed. Restarting...");
            fwReboot = true;
            return;
        }
        LOGF("fw: %s", err.c_str());   // fall back to a fresh download
    }
    runFwDownload(true);
}

void taskMain(void *) {
    Cmd cmd;
    for (;;) {
        if (xQueueReceive(queue, &cmd, portMAX_DELAY) != pdTRUE) continue;
        switch (cmd.type) {
        case CMD_CHAT:
            runChat(cmd.chatId, cmd.body);
            delete cmd.body;
            break;
        case CMD_MODELS: runModels(); break;
        case CMD_PAIR_START: runPairStart(); break;
        case CMD_PAIR_POLL: runPairPoll(); break;
        case CMD_PAIR_REGISTER: runPairRegister(); break;
        case CMD_FW_CHECK: runFwCheck(); fwQueued = false; break;
        case CMD_FW_INSTALL: runFwInstall(); fwQueued = false; break;
        case CMD_FW_STAGE: runFwDownload(false); fwQueued = false; break;
        }
    }
}

} // namespace

namespace Gateway {

void begin() {
    lock = xSemaphoreCreateMutex();
    queue = xQueueCreate(4, sizeof(Cmd));
    // TLS handshakes need a large stack.
    xTaskCreatePinnedToCore(taskMain, "gateway", 16384, nullptr, 1, &task, 0);
    if (Settings::hasToken()) pairSt = CC_PAIR_PAIRED;
    if (Ota::staged()) fwSt = CC_FW_STAGED;
}

void queueCmd(CmdType t) {
    Cmd cmd{t, 0, nullptr};
    xQueueSend(queue, &cmd, 0);
}

void loop() {
    uint32_t now = millis();

    // Automatic updates: check every FW_CHECK_EVERY_MS, then download in the
    // background while nobody is chatting. Installing is always the user's
    // choice (calculator menu or console).
    if (!fwQueued && state != G_RUNNING && configured() && WifiMgr::connected() &&
        !Ota::active() && pairSt == CC_PAIR_PAIRED) {
        uint32_t up = WifiMgr::connectedSinceMs();
        bool due = fwLastCheck ? now - fwLastCheck > FW_CHECK_EVERY_MS
                               : up && now - up > FW_CHECK_FIRST_MS;
        if (due && fwSt != CC_FW_DOWNLOADING && fwSt != CC_FW_READY) {
            fwQueued = true;
            fwSilent = true;
            fwLastCheck = now;
            queueCmd(CMD_FW_CHECK);
        } else if (fwSt == CC_FW_AVAILABLE && now - lastChatMs > FW_STAGE_IDLE_MS) {
            fwQueued = true;
            queueCmd(CMD_FW_STAGE);
        }
    }

    if (pairSt == CC_PAIR_WAITING) {
        if (now - pairStartMs > PAIR_MAX_MS) {
            setPair(CC_PAIR_FAILED, "Code expired. Start again.");
        } else if (!pairPollQueued && now - pairPollMs > PAIR_POLL_MS) {
            pairPollMs = now;
            pairPollQueued = true;
            queueCmd(CMD_PAIR_POLL);
        }
    }
}

void pairStart() {
    if (pairSt == CC_PAIR_REQUEST || pairSt == CC_PAIR_WAITING) return;
    setPair(CC_PAIR_REQUEST, "Asking the gateway for a code...");
    queueCmd(CMD_PAIR_START);
}

void pairRegister(const String &name, const String &pin) {
    if (pairSt == CC_PAIR_REQUEST || pairSt == CC_PAIR_WAITING) return;
    {
        Lock l;
        regName_ = name;
        regPin_ = pin;
    }
    setPair(CC_PAIR_REQUEST, "Setting up with the server...");
    queueCmd(CMD_PAIR_REGISTER);
}

void pairCancel() {
    if (pairSt == CC_PAIR_REQUEST || pairSt == CC_PAIR_WAITING)
        setPair(Settings::hasToken() ? CC_PAIR_PAIRED : CC_PAIR_NONE, "");
}

void pairForget() {
    Settings::setToken("");
    Settings::setDeviceName("");
    setPair(CC_PAIR_NONE, "Token deleted.");
}

uint8_t pairState() { return pairSt; }
String pairCode() { Lock l; return pairCode_; }
String pairMessage() { Lock l; return pairMsg_; }

void fwCheck() {
    if (fwSt == CC_FW_CHECKING || fwSt == CC_FW_DOWNLOADING) return;
    setFw(CC_FW_CHECKING, "Checking...");
    fwQueued = true;
    fwSilent = false;
    queueCmd(CMD_FW_CHECK);
}

void fwInstall() {
    if (fwSt != CC_FW_AVAILABLE && fwSt != CC_FW_STAGED) return;
    stageCancel = true;    // a background download in flight yields
    setFw(CC_FW_DOWNLOADING, fwSt == CC_FW_STAGED ? "Installing..." : "Starting download...");
    fwQueued = true;
    queueCmd(CMD_FW_INSTALL);
}

bool updateReady() { return fwSt == CC_FW_AVAILABLE || fwSt == CC_FW_STAGED; }

uint8_t fwState() { return fwSt; }
String fwAvailable() { Lock l; return fwAvail_; }
String fwMessage() { Lock l; return fwMsg_; }
bool fwRebootPending() { return fwReboot; }

bool configured() {
    return parseGatewayUrl(Settings::gatewayUrl().c_str()).valid && Settings::hasToken();
}

bool busy() { return state == G_RUNNING; }

bool startChat(uint16_t chatId, std::string body) {
    lastChatMs = millis();
    stageCancel = true;     // never make a chat wait for a background download
    {
        Lock l;
        if (state == G_RUNNING) return false;
        textLen = 0;
        truncated = false;
        errMsg[0] = '\0';
        exists = true;
        finishedPending = false;
        genChatId = chatId;
        cancelReq = false;
        state = G_RUNNING;
    }
    // Add the selected model, if any.
    String id = Settings::modelId();
    if (id.length()) {
        JsonDocument doc;
        if (deserializeJson(doc, body) == DeserializationError::Ok) {
            doc["model"] = id;
            body.clear();
            serializeJson(doc, body);
        }
    }
    Cmd cmd{CMD_CHAT, chatId, new std::string(std::move(body))};
    if (xQueueSend(queue, &cmd, 0) != pdTRUE) {
        delete cmd.body;
        setError("Gateway queue full.");
        return true;
    }
    return true;
}

void cancel() {
    if (state == G_RUNNING) cancelReq = true;
}

bool hasGeneration() { return exists; }

size_t readStream(uint16_t offset, uint8_t *out, size_t cap, uint8_t *flags) {
    Lock l;
    *flags = 0;
    if (!exists) {
        *flags = CC_STREAM_IDLE | CC_STREAM_DONE;
        return 0;
    }
    bool finished = state != G_RUNNING;
    // With streaming off, hold text back until the reply is complete.
    if (!finished && !Settings::streaming()) return 0;

    size_t n = 0;
    if (offset < textLen) {
        n = textLen - offset;
        if (n > cap) n = cap;
        memcpy(out, text + offset, n);
        if (finished && offset + n == textLen && state != G_ERROR) *flags |= CC_STREAM_DONE;
    } else if (finished) {
        if (state == G_ERROR) {
            n = strlen(errMsg);
            if (n > cap) n = cap;
            memcpy(out, errMsg, n);
            *flags |= CC_STREAM_ERROR | CC_STREAM_DONE;
        } else {
            *flags |= CC_STREAM_DONE;
        }
    }
    if (truncated && (*flags & CC_STREAM_DONE)) *flags |= CC_STREAM_TRUNCATED;
    return n;
}

bool takeFinished(uint16_t *chatId, std::string *out, bool *cancelled, bool *error) {
    Lock l;
    if (!finishedPending) return false;
    finishedPending = false;
    *chatId = genChatId;
    out->assign(text, textLen);
    *cancelled = state == G_CANCELLED;
    *error = state == G_ERROR;
    return true;
}

std::string buildChatBody(const std::string &tr) {
    // Split the flat transcript into messages, newest last.
    struct Msg { char role; size_t start, len; };
    std::vector<Msg> msgs;
    for (size_t i = 0; i < tr.size();) {
        char role = tr[i];
        if (role != CC_ROLE_USER && role != CC_ROLE_ASSISTANT) { i++; continue; }
        size_t j = i + 1;
        while (j < tr.size() && tr[j] != CC_ROLE_USER && tr[j] != CC_ROLE_ASSISTANT) j++;
        if (j > i + 1) msgs.push_back({role, i + 1, j - i - 1});
        i = j;
    }
    // Keep the newest messages within the context budget.
    size_t total = 0, first = msgs.size();
    while (first > 0 && total + msgs[first - 1].len <= CHAT_CONTEXT_MAX) total += msgs[--first].len;
    if (first == msgs.size() && !msgs.empty()) first = msgs.size() - 1;
    while (first < msgs.size() && msgs[first].role != CC_ROLE_USER) first++;

    JsonDocument doc;
    JsonArray arr = doc["messages"].to<JsonArray>();
    for (size_t k = first; k < msgs.size(); k++) {
        JsonObject m = arr.add<JsonObject>();
        m["role"] = msgs[k].role == CC_ROLE_USER ? "user" : "assistant";
        m["content"] = tr.substr(msgs[k].start, msgs[k].len);
    }
    doc["max_chars"] = GW_MAX_CHARS;
    std::string out;
    serializeJson(doc, out);
    return out;
}

void refreshModels() {
    Cmd cmd{CMD_MODELS, 0, nullptr};
    xQueueSend(queue, &cmd, 0);
}

bool modelsLoaded() { return modelsOk; }

String modelLabels() {
    Lock l;
    String s;
    for (size_t i = 0; i < models.size(); i++) {
        if (i) s += '\n';
        s += models[i].label;
    }
    return s;
}

String currentModelLabel() {
    Lock l;
    String id = Settings::modelId();
    if (!id.length()) id = defaultModel;
    for (auto &m : models)
        if (m.id == id) return m.label;
    return id;
}

bool selectModelByLabel(const String &label) {
    Lock l;
    for (auto &m : models) {
        if (m.label == label || m.id == label) {
            Settings::setModelId(m.id);
            return true;
        }
    }
    return false;
}

String lastError() { return lastErr; }
uint32_t requestCount() { return requests; }
uint32_t lastFirstByteMs() { return firstByteMs; }

} // namespace Gateway
