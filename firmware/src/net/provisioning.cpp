#include "provisioning.h"

#include <ArduinoJson.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>

#include <calcchat_protocol.h>

#include "config.h"
#include "log.h"
#include "net/http_stream.h"
#include "storage/settings.h"
#include "wifi_manager.h"

namespace {

WebServer *server = nullptr;
bool active_ = false;
String ssid_, pass_;
uint32_t startedAt = 0;
uint32_t connectedAt = 0;

// Page markup is static. Dynamic values (SSIDs, URL) are inserted by the
// script via textContent / value, never as HTML, so a hostile network name
// cannot inject markup.
const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>CalcChat setup</title>
<style>
:root{--bg:#101416;--panel:#182024;--text:#F1F5F9;--muted:#8A9AA5;--accent:#6EE7B7;--err:#F87171}
body{margin:0;background:var(--bg);color:var(--text);font:16px/1.4 system-ui,sans-serif}
main{max-width:480px;margin:0 auto;padding:16px}
h1{font-size:22px;margin:8px 0 4px}h1 span{color:var(--accent)}
p{color:var(--muted);margin:4px 0 16px}
label{display:block;margin:14px 0 6px;color:var(--muted);font-size:14px}
input,select,button{width:100%;box-sizing:border-box;font:inherit;padding:10px;border-radius:8px;
border:1px solid #2A363E;background:var(--panel);color:var(--text)}
button{background:var(--accent);color:#0B1210;border:0;font-weight:600;margin-top:18px}
.row{display:flex;gap:8px}.row button{width:auto;margin-top:0;background:var(--panel);color:var(--text);border:1px solid #2A363E}
#status{margin-top:16px;padding:10px;border-radius:8px;background:var(--panel);min-height:1.4em}
small{color:var(--muted)}
</style></head><body><main>
<h1>Calc<span>Chat</span> setup</h1>
<p>Pick a 2.4 GHz Wi-Fi network for your calculator.</p>
<form id="f">
<label for="net">Network</label>
<div class="row"><select id="net"><option value="">Scanning...</option></select>
<button type="button" id="rescan">Rescan</button></div>
<label for="ssid">Network name</label>
<input id="ssid" name="ssid" maxlength="32" autocomplete="off" required>
<label for="pass">Password</label>
<input id="pass" name="pass" type="password" maxlength="63" autocomplete="off">
<label for="gw">Gateway URL</label>
<input id="gw" name="gw" placeholder="https://calcchat-gateway.example.workers.dev" autocomplete="off">
<label for="tok">Device token</label>
<input id="tok" name="tok" type="password" autocomplete="off">
<small id="tokhint"></small>
<button type="submit">Save and connect</button>
</form>
<div id="status"></div>
</main><script>
const $=id=>document.getElementById(id);
async function scan(){
 $('net').innerHTML='';const o=document.createElement('option');o.textContent='Scanning...';$('net').append(o);
 for(let i=0;i<20;i++){const r=await fetch('/scan').then(r=>r.json()).catch(()=>null);
  if(r&&r.state==='done'){$('net').innerHTML='';const h=document.createElement('option');
   h.value='';h.textContent=r.networks.length?'Choose a network':'No networks found';$('net').append(h);
   for(const n of r.networks){const e=document.createElement('option');e.value=n.ssid;
    e.textContent=n.ssid+(n.secure?'':' (open)')+'  '+n.rssi+' dBm';$('net').append(e);}return;}
  await new Promise(r=>setTimeout(r,700));}
}
$('net').onchange=()=>{if($('net').value)$('ssid').value=$('net').value;};
$('rescan').onclick=scan;
fetch('/info').then(r=>r.json()).then(i=>{$('gw').value=i.gateway||'';
 $('tokhint').textContent=i.token?'A token is saved. Leave blank to keep it.':'Paste the token from backend/.device-token';});
async function poll(){const s=await fetch('/status').then(r=>r.json()).catch(()=>null);if(!s)return;
 $('status').textContent=s.state==='connected'?'Connected to '+s.ssid+' ('+s.ip+'). You can close this page.':
  s.state==='failed'?'Could not connect. Check the password.':'Connecting to '+s.ssid+'...';
 if(s.state!=='connected')setTimeout(poll,1500);}
$('f').onsubmit=async e=>{e.preventDefault();$('status').textContent='Saving...';
 const b=new URLSearchParams({ssid:$('ssid').value,pass:$('pass').value,gw:$('gw').value,tok:$('tok').value});
 const r=await fetch('/save',{method:'POST',body:b}).then(r=>r.json()).catch(()=>({ok:false,error:'No reply'}));
 if(!r.ok){$('status').textContent=r.error;return;}$('pass').value='';$('tok').value='';poll();};
scan();
</script></body></html>)HTML";

void sendJson(int code, JsonDocument &doc) {
    String out;
    serializeJson(doc, out);
    server->sendHeader("Cache-Control", "no-store");
    server->send(code, "application/json", out);
}

void handleRoot() {
    server->sendHeader("Cache-Control", "no-store");
    server->send_P(200, "text/html", PAGE);
}

void handleScan() {
    JsonDocument doc;
    uint8_t st = WifiMgr::scanState();
    if (st == CC_SCAN_DONE && WifiMgr::scanCount() == 0) {
        WifiMgr::startScan();
        st = WifiMgr::scanState();
    }
    doc["state"] = st == CC_SCAN_DONE ? "done" : st == CC_SCAN_RUNNING ? "running" : "failed";
    JsonArray arr = doc["networks"].to<JsonArray>();
    if (st == CC_SCAN_DONE) {
        for (int i = 0; i < WifiMgr::scanCount(); i++) {
            JsonObject n = arr.add<JsonObject>();
            n["ssid"] = WifiMgr::scanSsid(i);
            n["rssi"] = WifiMgr::scanRssi(i);
            n["secure"] = WifiMgr::scanSecure(i);
        }
    } else if (st == CC_SCAN_FAILED) {
        WifiMgr::startScan();
    }
    sendJson(200, doc);
}

void handleInfo() {
    JsonDocument doc;
    doc["gateway"] = Settings::gatewayUrl();
    doc["token"] = Settings::hasToken();   // never the value
    sendJson(200, doc);
}

void handleStatus() {
    JsonDocument doc;
    uint8_t s = WifiMgr::state();
    doc["state"] = s == CC_WIFI_CONNECTED ? "connected" : s == CC_WIFI_FAILED ? "failed" : "connecting";
    doc["ssid"] = WifiMgr::ssid();
    doc["ip"] = WifiMgr::ip();
    sendJson(200, doc);
}

void handleSave() {
    JsonDocument doc;
    String ssid = server->arg("ssid");
    String pass = server->arg("pass");
    String gw = server->arg("gw");
    String tok = server->arg("tok");
    ssid.trim();
    gw.trim();
    tok.trim();

    auto bad = [&](const char *msg) {
        doc["ok"] = false;
        doc["error"] = msg;
        sendJson(400, doc);
    };
    if (!ssid.length() || ssid.length() > CC_MAX_SSID) return bad("Enter a network name (max 32 characters).");
    if (pass.length() > CC_MAX_WIFI_PASS) return bad("Password is too long.");
    if (pass.length() && pass.length() < 8) return bad("WPA2 passwords are at least 8 characters.");
    if (gw.length() && !parseGatewayUrl(gw.c_str()).valid) return bad("Gateway URL must look like https://name.workers.dev");
    if (tok.length() && (tok.length() < 16 || tok.length() > 128)) return bad("Device token looks wrong (16-128 characters).");

    if (gw.length()) Settings::setGatewayUrl(gw);
    if (tok.length()) Settings::setToken(tok);
    WifiMgr::connectTo(ssid, pass);
    LOGF("setup: saved network (len %u), gateway %s, token %s", ssid.length(),
         gw.length() ? "updated" : "kept", tok.length() ? "updated" : "kept");
    doc["ok"] = true;
    sendJson(200, doc);
}

String randomPassword() {
    // No look-alike characters (0/O, 1/l/I): it is typed from the calculator screen.
    static const char ALPHABET[] = "abcdefghjkmnpqrstuvwxyz23456789";
    String p;
    for (int i = 0; i < 12; i++) {
        if (i == 4 || i == 8) p += '-';
        p += ALPHABET[esp_random() % (sizeof(ALPHABET) - 1)];
    }
    return p;
}

} // namespace

namespace Provision {

void start() {
    if (active_) return;
    uint8_t mac[6];
    WiFi.macAddress(mac);
    char name[16];
    snprintf(name, sizeof name, "CALC-%02X%02X", mac[4], mac[5]);
    ssid_ = name;
    pass_ = randomPassword();

    WifiMgr::setProvisioning(true);
    if (!WiFi.softAP(ssid_.c_str(), pass_.c_str(), 1, 0, 2)) {
        LOGF("setup: softAP failed");
        WifiMgr::setProvisioning(false);
        return;
    }
    server = new WebServer(80);
    server->on("/", HTTP_GET, handleRoot);
    server->on("/scan", HTTP_GET, handleScan);
    server->on("/info", HTTP_GET, handleInfo);
    server->on("/status", HTTP_GET, handleStatus);
    server->on("/save", HTTP_POST, handleSave);
    server->onNotFound([] { server->sendHeader("Location", "/"); server->send(302, "text/plain", ""); });
    server->begin();
    WifiMgr::startScan();

    active_ = true;
    startedAt = millis();
    connectedAt = 0;
    LOGF("setup: hotspot %s up at %s", ssid_.c_str(), WiFi.softAPIP().toString().c_str());
}

void stop() {
    if (!active_) return;
    server->stop();
    delete server;
    server = nullptr;
    WiFi.softAPdisconnect(true);
    WifiMgr::setProvisioning(false);
    active_ = false;
    LOGF("setup: hotspot off");
}

void loop() {
    if (!active_) return;
    server->handleClient();
    uint32_t now = millis();
    if (WifiMgr::connected()) {
        if (!connectedAt) connectedAt = now;
        if (now - connectedAt > PROVISION_LINGER_MS) stop();   // let the page show success
    } else {
        connectedAt = 0;
    }
    if (active_ && now - startedAt > PROVISION_MAX_MS) stop();
}

bool active() { return active_; }
String apSsid() { return ssid_; }
String apPassword() { return pass_; }
String url() { return "http://192.168.4.1"; }

} // namespace Provision
