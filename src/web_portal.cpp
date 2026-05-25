#include "web_portal.h"
#include "config_store.h"
#include "wifi_manager.h"
#include "led_status.h"
#include "usb_hid.h"
#include "fnc_client.h"
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <esp_log.h>

static const char* TAG = "WEB";

static AsyncWebServer s_server(80);
static AsyncWebSocket s_ws("/ws");

static bool s_editMode = false;

// ── Helper: serialize doc and send JSON response ──────────────
static void sendJson(AsyncWebServerRequest* req, JsonDocument& doc, int code = 200) {
    String out;
    serializeJson(doc, out);
    req->send(code, "application/json", out);
}

// ── Helper: register a POST handler that accumulates JSON body ─
using JsonHandler = std::function<void(AsyncWebServerRequest*, JsonDocument&)>;

static void onPostJson(const char* uri, JsonHandler cb) {
    s_server.on(uri, HTTP_POST,
        [cb](AsyncWebServerRequest* req) {
            auto* buf = static_cast<String*>(req->_tempObject);
            if (!buf) { req->send(400); return; }
            JsonDocument doc;
            DeserializationError err = deserializeJson(doc, *buf);
            delete buf;
            req->_tempObject = nullptr;
            if (err) {
                req->send(400, "application/json", "{\"error\":\"invalid json\"}");
                return;
            }
            cb(req, doc);
        },
        nullptr,
        [](AsyncWebServerRequest* req, uint8_t* data, size_t len,
           size_t index, size_t /*total*/) {
            if (index == 0) req->_tempObject = new String();
            static_cast<String*>(req->_tempObject)->concat(
                reinterpret_cast<const char*>(data), len);
        }
    );
}

// ── GET /api/config ───────────────────────────────────────────
static void handleGetConfig(AsyncWebServerRequest* req) {
    JsonDocument doc;
    configToJson(doc);
    sendJson(req, doc);
}

// ── GET /api/status ───────────────────────────────────────────
static void handleGetStatus(AsyncWebServerRequest* req) {
    JsonDocument doc;
    WifiState ws = wifiGetState();
    doc["wifi_state"]    = ws == WifiState::STA_CONNECTED ? "connected"  :
                           ws == WifiState::CONNECTING    ? "connecting" :
                           ws == WifiState::AP_ONLY       ? "ap_only"    : "init";
    doc["sta_ip"]        = wifiStaIP();
    doc["ap_ip"]         = wifiApIP();
    doc["hid_connected"] = usbHidConnected();
    doc["fnc_connected"] = fncClientConnected();
    doc["kro"]           = usbHidKro();
    doc["mapping_count"] = configGet().mappingCount;
    sendJson(req, doc);
}

// ── Routes ────────────────────────────────────────────────────
static void setupRoutes() {
    s_server.on("/api/config", HTTP_GET, handleGetConfig);
    s_server.on("/api/status", HTTP_GET, handleGetStatus);

    // POST /api/config  — save everything (settings + mapping)
    onPostJson("/api/config", [](AsyncWebServerRequest* req, JsonDocument& doc) {
        String raw;
        serializeJson(doc, raw);
        ESP_LOGI(TAG, "POST /api/config (%u bytes): %.256s%s",
                 raw.length(), raw.c_str(), raw.length() > 256 ? "…" : "");

        // Capture FNC parameters before overwriting
        const String oldHost = configGet().fluidnc.host;
        uint16_t     oldPort = configGet().fluidnc.port;

        configFromJson(doc);

        AppConfig& c = configGet();
        ledSetEnabled(c.module.ledEnabled);
        ledSetBrightness(c.module.ledBrightness);

        // Reconnect FNC if host or port changed (no reboot required)
        if (!c.fluidnc.host.isEmpty() &&
            (c.fluidnc.host != oldHost || c.fluidnc.port != oldPort)) {
            fncClientRequestReconfigure(c.fluidnc.host, c.fluidnc.port);
            ESP_LOGI(TAG, "FNC reconfig → %s:%d", c.fluidnc.host.c_str(), c.fluidnc.port);
        }

        bool saved = configSave();
        req->send(200, "application/json",
                  saved ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"LittleFS write failed\"}");
    });

    // POST /api/fnc/send  {"cmd":"..."}
    onPostJson("/api/fnc/send", [](AsyncWebServerRequest* req, JsonDocument& doc) {
        if (!doc["cmd"].is<const char*>()) {
            req->send(400, "application/json", "{\"error\":\"missing cmd\"}");
            return;
        }
        String cmd = doc["cmd"].as<String>();
        if (!fncClientConnected()) {
            req->send(200, "application/json", "{\"ok\":false,\"error\":\"not connected\"}");
            return;
        }
        fncClientSend(cmd);
        req->send(200, "application/json", "{\"ok\":true}");
        ESP_LOGI(TAG, "FNC send → %s", cmd.c_str());
    });

    // POST /api/editmode  {"active": true|false}
    onPostJson("/api/editmode", [](AsyncWebServerRequest* req, JsonDocument& doc) {
        if (!doc["active"].isNull()) {
            s_editMode = doc["active"].as<bool>();
            ESP_LOGI(TAG, "edit mode %s", s_editMode ? "ON" : "OFF");
        }
        req->send(200, "application/json", "{\"ok\":true}");
    });

    // POST /api/reboot
    s_server.on("/api/reboot", HTTP_POST, [](AsyncWebServerRequest* req) {
        req->send(200, "application/json", "{\"ok\":true}");
        delay(300);
        ESP.restart();
    });

    // WebSocket /ws
    s_ws.onEvent([](AsyncWebSocket* /*srv*/, AsyncWebSocketClient* client,
                    AwsEventType type, void* /*arg*/,
                    uint8_t* /*data*/, size_t /*len*/) {
        if (type == WS_EVT_CONNECT) {
            ESP_LOGD(TAG, "WS client #%u connected", client->id());
            webPortalBroadcastStatus();
        } else if (type == WS_EVT_DISCONNECT) {
            ESP_LOGD(TAG, "WS client #%u disconnected", client->id());
        }
    });
    s_server.addHandler(&s_ws);

    // Static files — registered last so API routes take priority
    s_server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");

    s_server.onNotFound([](AsyncWebServerRequest* req) {
        req->send(404, "text/plain", "Not found");
    });
}

// ── Public API ────────────────────────────────────────────────
void webPortalInit() {
    setupRoutes();
    s_server.begin();
    ESP_LOGI(TAG, "HTTP started on port 80");
}

void webPortalBroadcastFncLine(const String& line) {
    if (s_ws.count() == 0) return;
    JsonDocument doc;
    doc["type"] = "fnc";
    doc["text"] = line;
    String out;
    serializeJson(doc, out);
    s_ws.textAll(out);
}

void webPortalBroadcastStatus() {
    if (s_ws.count() == 0) return;
    JsonDocument doc;
    doc["type"] = "status";
    WifiState ws = wifiGetState();
    doc["wifi_state"]    = ws == WifiState::STA_CONNECTED ? "connected"  :
                           ws == WifiState::CONNECTING    ? "connecting" :
                           ws == WifiState::AP_ONLY       ? "ap_only"    : "init";
    doc["sta_ip"]        = wifiStaIP();
    doc["ap_ip"]         = wifiApIP();
    doc["hid_connected"] = usbHidConnected();
    doc["fnc_connected"] = fncClientConnected();
    doc["kro"]           = usbHidKro();
    String out;
    serializeJson(doc, out);
    s_ws.textAll(out);
}

bool webPortalIsEditMode() { return s_editMode; }

void webPortalNotifyKey(uint8_t kc, bool down, uint8_t modifier, const KeyAction* action) {
    if (s_ws.count() == 0) return;
    JsonDocument doc;
    if (kc == 0) {
        // Modifier-only (no regular key)
        doc["type"]     = "modifier";
        doc["modifier"] = modifier;
    } else {
        doc["type"]     = "key";
        doc["kc"]       = kc;
        doc["down"]     = down;
        doc["modifier"] = modifier;
        if (!action || !action->found) {
            doc["cmd"] = "";
        } else if (action->mode == CmdMode::ONCE) {
            doc["cmd"] = action->command;
        } else {
            // Jog: "STEP +X" or "CONT -Y"
            String desc = (action->mode == CmdMode::STEP) ? "STEP " : "CONT ";
            desc += (action->dir > 0) ? '+' : '-';
            desc += action->axis;
            doc["cmd"] = desc;
        }
    }
    String out;
    serializeJson(doc, out);
    s_ws.textAll(out);
}
