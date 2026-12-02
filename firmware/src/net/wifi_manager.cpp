#include "wifi_manager.h"

#include <Preferences.h>
#include <WiFi.h>

#include <calcchat_protocol.h>

#include "config.h"
#include "log.h"

namespace {

struct Profile {
    String ssid;
    String pass;
};

struct ScanItem {
    String ssid;
    int8_t rssi;
    bool secure;
};

Preferences store;
Profile profiles[WIFI_MAX_PROFILES];
int profileN = 0;

enum Phase { IDLE, ATTEMPT, CONNECTED, BACKOFF, FAILED_ALL };
Phase phase = IDLE;
int attemptIdx = 0;
uint32_t phaseStart = 0;
uint32_t connectedAt = 0;
bool lastFailed = false;
bool provisioning = false;
bool radioOn = false;

ScanItem scanItems[16];
int scanN = 0;
uint8_t scanSt = CC_SCAN_DONE;
bool scanPending = false;

void saveProfiles() {
    store.putUChar("n", (uint8_t)profileN);
    for (int i = 0; i < WIFI_MAX_PROFILES; i++) {
        String ks = String("s") + i, kp = String("p") + i;
        if (i < profileN) {
            store.putString(ks.c_str(), profiles[i].ssid);
            store.putString(kp.c_str(), profiles[i].pass);
        } else {
            store.remove(ks.c_str());
            store.remove(kp.c_str());
        }
    }
}

void loadProfiles() {
    profileN = store.getUChar("n", 0);
    if (profileN > WIFI_MAX_PROFILES) profileN = WIFI_MAX_PROFILES;
    int j = 0;
    for (int i = 0; i < profileN; i++) {
        String s = store.getString((String("s") + i).c_str(), "");
        if (!s.length()) continue;
        profiles[j].ssid = s;
        profiles[j].pass = store.getString((String("p") + i).c_str(), "");
        j++;
    }
    profileN = j;
}

void ensureRadio() {
    if (radioOn) return;
    WiFi.persistent(false);         // credentials live in our NVS namespace only
    WiFi.setAutoReconnect(false);   // this state machine reconnects
    WiFi.setHostname("calcchat");
    WiFi.mode(provisioning ? WIFI_AP_STA : WIFI_STA);
    radioOn = true;
}

void startAttempt(int idx) {
    ensureRadio();
    attemptIdx = idx;
    phase = ATTEMPT;
    phaseStart = millis();
    LOGF("wifi: connecting to profile %d", idx);
    WiFi.disconnect(false, false);
    const Profile &p = profiles[idx];
    if (p.pass.length()) WiFi.begin(p.ssid.c_str(), p.pass.c_str());
    else WiFi.begin(p.ssid.c_str());
}

void startCycle() {
    if (profileN == 0) {
        phase = IDLE;
        return;
    }
    startAttempt(0);
}

void collectScan(int n) {
    scanN = 0;
    for (int i = 0; i < n && scanN < 16; i++) {
        String s = WiFi.SSID(i);
        if (!s.length()) continue;      // hidden network
        int8_t r = (int8_t)WiFi.RSSI(i);
        bool sec = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
        bool dup = false;
        for (int k = 0; k < scanN; k++) {
            if (scanItems[k].ssid == s) {
                if (r > scanItems[k].rssi) scanItems[k].rssi = r;
                dup = true;
                break;
            }
        }
        if (!dup) scanItems[scanN++] = {s, r, sec};
    }
    // Strongest first.
    for (int i = 1; i < scanN; i++)
        for (int j = i; j > 0 && scanItems[j].rssi > scanItems[j - 1].rssi; j--)
            std::swap(scanItems[j], scanItems[j - 1]);
    WiFi.scanDelete();
}

} // namespace

namespace WifiMgr {

void begin() {
    store.begin("wifi", false);
    loadProfiles();
    LOGF("wifi: %d saved profile(s)", profileN);
    if (profileN) startCycle();
}

void loop() {
    uint32_t now = millis();

    if (scanPending) {
        int16_t r = WiFi.scanComplete();
        if (r >= 0) {
            collectScan(r);
            scanSt = CC_SCAN_DONE;
            scanPending = false;
        } else if (r == WIFI_SCAN_FAILED) {
            scanSt = CC_SCAN_FAILED;
            scanPending = false;
        }
    }

    wl_status_t st = radioOn ? WiFi.status() : WL_DISCONNECTED;

    switch (phase) {
    case IDLE:
        break;
    case ATTEMPT:
        if (st == WL_CONNECTED) {
            phase = CONNECTED;
            connectedAt = now;
            lastFailed = false;
            // Successful network becomes top priority.
            if (attemptIdx != 0) {
                Profile p = profiles[attemptIdx];
                for (int i = attemptIdx; i > 0; i--) profiles[i] = profiles[i - 1];
                profiles[0] = p;
                saveProfiles();
                attemptIdx = 0;
            }
            LOGF("wifi: connected, rssi %d, ip %s", WiFi.RSSI(), WiFi.localIP().toString().c_str());
        } else if (now - phaseStart > WIFI_ATTEMPT_MS ||
                   st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL) {
            if (now - phaseStart < 1500) break;   // let the driver settle
            if (attemptIdx + 1 < profileN) {
                startAttempt(attemptIdx + 1);
            } else {
                LOGF("wifi: all profiles failed");
                lastFailed = true;
                phase = BACKOFF;
                phaseStart = now;
            }
        }
        break;
    case CONNECTED:
        if (st != WL_CONNECTED) {
            LOGF("wifi: connection lost");
            connectedAt = 0;
            startCycle();
        }
        break;
    case BACKOFF:
        if (now - phaseStart > WIFI_RETRY_MS) startCycle();
        break;
    case FAILED_ALL:
        break;
    }
}

void shutdown() {
    if (!radioOn) return;
    WiFi.scanDelete();
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    radioOn = false;
    phase = IDLE;
    connectedAt = 0;
}

bool connected() { return phase == CONNECTED && WiFi.status() == WL_CONNECTED; }

uint8_t state() {
    if (connected()) return CC_WIFI_CONNECTED;
    if (provisioning) return CC_WIFI_PROVISIONING;
    if (profileN == 0) return CC_WIFI_NO_PROFILE;
    if (phase == ATTEMPT) return CC_WIFI_CONNECTING;
    if (lastFailed) return CC_WIFI_FAILED;
    return radioOn ? CC_WIFI_CONNECTING : CC_WIFI_OFF;
}

int8_t rssi() { return connected() ? (int8_t)WiFi.RSSI() : 0; }
String ssid() {
    if (connected()) return WiFi.SSID();
    if (phase == ATTEMPT && attemptIdx < profileN) return profiles[attemptIdx].ssid;
    return "";
}
String ip() { return connected() ? WiFi.localIP().toString() : String(""); }
uint32_t connectedSinceMs() { return connected() ? connectedAt : 0; }

int profileCount() { return profileN; }
String profileSsid(int i) { return (i >= 0 && i < profileN) ? profiles[i].ssid : String(""); }

bool forget(int i) {
    if (i < 0 || i >= profileN) return false;
    bool wasCurrent = connected() && WiFi.SSID() == profiles[i].ssid;
    for (int k = i; k + 1 < profileN; k++) profiles[k] = profiles[k + 1];
    profileN--;
    profiles[profileN] = Profile{};
    saveProfiles();
    if (wasCurrent) {
        WiFi.disconnect(false, false);
        connectedAt = 0;
        startCycle();
    }
    return true;
}

bool connectTo(const String &ssidIn, const String &password) {
    if (!ssidIn.length() || ssidIn.length() > CC_MAX_SSID || password.length() > CC_MAX_WIFI_PASS)
        return false;
    // Move/insert at the top.
    int found = -1;
    for (int i = 0; i < profileN; i++)
        if (profiles[i].ssid == ssidIn) found = i;
    if (found < 0) {
        if (profileN == WIFI_MAX_PROFILES) found = profileN - 1;   // drop lowest priority
        else found = profileN++;
    }
    for (int i = found; i > 0; i--) profiles[i] = profiles[i - 1];
    profiles[0] = {ssidIn, password};
    saveProfiles();
    lastFailed = false;
    startAttempt(0);
    return true;
}

void startScan() {
    ensureRadio();
    if (scanPending) return;
    // Scanning during a connection attempt can fail; the caller polls.
    int16_t r = WiFi.scanNetworks(true /*async*/, false /*hidden*/);
    scanPending = r == WIFI_SCAN_RUNNING || r >= 0;
    scanSt = scanPending ? CC_SCAN_RUNNING : CC_SCAN_FAILED;
    if (r >= 0) {      // completed synchronously
        collectScan(r);
        scanSt = CC_SCAN_DONE;
        scanPending = false;
    }
}

uint8_t scanState() { return scanSt; }
int scanCount() { return scanN; }
String scanSsid(int i) { return (i >= 0 && i < scanN) ? scanItems[i].ssid : String(""); }
int8_t scanRssi(int i) { return (i >= 0 && i < scanN) ? scanItems[i].rssi : 0; }
bool scanSecure(int i) { return (i >= 0 && i < scanN) && scanItems[i].secure; }

void setProvisioning(bool on) {
    provisioning = on;
    if (on) {
        radioOn = false;     // re-enter with AP+STA
        ensureRadio();
        WiFi.mode(WIFI_AP_STA);
    } else if (radioOn) {
        WiFi.mode(WIFI_STA);
    }
}

} // namespace WifiMgr
