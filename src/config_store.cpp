#include "config_store.h"
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <esp_log.h>

static const char* TAG  = "CFG";
static const char* PATH = "/config.json";
static AppConfig   s_cfg;

static bool configLoad();   // forward declaration (defined after configInit)

// ── Helpers internes ──────────────────────────────────────────

static CmdMode modeFromStr(const char* s) {
    if (!s) return CmdMode::ONCE;
    if (strcmp(s, "step") == 0) return CmdMode::STEP;
    if (strcmp(s, "cont") == 0) return CmdMode::CONT;
    return CmdMode::ONCE;
}

static const char* modeToStr(CmdMode m) {
    switch (m) {
        case CmdMode::STEP: return "step";
        case CmdMode::CONT: return "cont";
        default:            return "once";
    }
}

// ── JSON helpers ──────────────────────────────────────────────

void configFromJson(JsonDocument& doc) {
    if (doc["module"].is<JsonObject>()) {
        s_cfg.module.ledEnabled    = doc["module"]["led_enabled"]    | s_cfg.module.ledEnabled;
        s_cfg.module.ledBrightness = doc["module"]["led_brightness"] | s_cfg.module.ledBrightness;
        s_cfg.module.ledPin        = doc["module"]["led_pin"]        | s_cfg.module.ledPin;
        s_cfg.module.hostname      = doc["module"]["hostname"]       | s_cfg.module.hostname;
        s_cfg.module.apSsid        = doc["module"]["ap_ssid"]        | s_cfg.module.apSsid;
        s_cfg.module.apPass        = doc["module"]["ap_pass"]        | s_cfg.module.apPass;
    }
    if (doc["wifi"].is<JsonObject>()) {
        s_cfg.wifi.ssid     = doc["wifi"]["ssid"]     | s_cfg.wifi.ssid;
        s_cfg.wifi.password = doc["wifi"]["password"] | s_cfg.wifi.password;
    }
    if (doc["fluidnc"].is<JsonObject>()) {
        s_cfg.fluidnc.host         = doc["fluidnc"]["host"]          | s_cfg.fluidnc.host;
        s_cfg.fluidnc.port         = doc["fluidnc"]["port"]          | s_cfg.fluidnc.port;
        s_cfg.fluidnc.pollInterval = doc["fluidnc"]["poll_interval"] | s_cfg.fluidnc.pollInterval;
    }
    if (doc["controller"].is<JsonObject>()) {
        s_cfg.controller.vidFilter = doc["controller"]["vid_filter"] | s_cfg.controller.vidFilter;
        s_cfg.controller.pidFilter = doc["controller"]["pid_filter"] | s_cfg.controller.pidFilter;
    }
    if (doc["mapping"].is<JsonArray>()) {
        s_cfg.mappingCount = 0;
        for (JsonVariant v : doc["mapping"].as<JsonArray>()) {
            if (s_cfg.mappingCount >= AppConfig::MAX_MAPPING) break;
            uint8_t kc = v["kc"] | (uint8_t)0;
            if (!kc) continue;

            MappingEntry& e = s_cfg.mapping[s_cfg.mappingCount];
            e.keycode  = kc;
            e.modifier = v["mod"] | (uint8_t)0;
            e.mode     = modeFromStr(v["mode"] | "once");
            e.command  = v["cmd"]  | "";

            // Axis: first char of "axis" (default 'X')
            const char* axStr = v["axis"] | "X";
            e.axis = (axStr && axStr[0]) ? axStr[0] : 'X';

            e.dir  = (int8_t)(v["dir"]  | (int)1);
            e.step = v["step"] | 1.0f;
            e.feed = v["feed"] | (uint32_t)1000;

            s_cfg.mappingCount++;
        }
        ESP_LOGI(TAG, "mapping loaded: %d entries", s_cfg.mappingCount);
    }
}

void configToJson(JsonDocument& doc) {
    doc["module"]["led_enabled"]    = s_cfg.module.ledEnabled;
    doc["module"]["led_brightness"] = s_cfg.module.ledBrightness;
    doc["module"]["led_pin"]        = s_cfg.module.ledPin;
    doc["module"]["hostname"]       = s_cfg.module.hostname;
    doc["module"]["ap_ssid"]        = s_cfg.module.apSsid;
    doc["module"]["ap_pass"]        = s_cfg.module.apPass;

    doc["wifi"]["ssid"]     = s_cfg.wifi.ssid;
    doc["wifi"]["password"] = s_cfg.wifi.password;

    doc["fluidnc"]["host"]          = s_cfg.fluidnc.host;
    doc["fluidnc"]["port"]          = s_cfg.fluidnc.port;
    doc["fluidnc"]["poll_interval"] = s_cfg.fluidnc.pollInterval;

    doc["controller"]["vid_filter"] = s_cfg.controller.vidFilter;
    doc["controller"]["pid_filter"] = s_cfg.controller.pidFilter;

    JsonArray arr = doc["mapping"].to<JsonArray>();
    for (int i = 0; i < s_cfg.mappingCount; i++) {
        const MappingEntry& e = s_cfg.mapping[i];
        JsonObject obj = arr.add<JsonObject>();
        obj["kc"]   = e.keycode;
        if (e.modifier) obj["mod"] = e.modifier;
        obj["mode"] = modeToStr(e.mode);

        switch (e.mode) {
            case CmdMode::ONCE:
                obj["cmd"] = e.command;
                break;
            case CmdMode::STEP: {
                char ax[2] = { e.axis, '\0' };
                obj["axis"] = ax;
                obj["dir"]  = e.dir;
                obj["step"] = e.step;
                obj["feed"] = e.feed;
                break;
            }
            case CmdMode::CONT: {
                char ax[2] = { e.axis, '\0' };
                obj["axis"] = ax;
                obj["dir"]  = e.dir;
                obj["feed"] = e.feed;
                break;
            }
        }
    }
}

// ── Init ──────────────────────────────────────────────────────
bool configInit() {
    if (!LittleFS.begin(true)) {
        ESP_LOGE(TAG, "LittleFS mount failed");
        return false;
    }
    ESP_LOGI(TAG, "LittleFS OK  total=%uKB  used=%uKB",
             (unsigned)(LittleFS.totalBytes() / 1024),
             (unsigned)(LittleFS.usedBytes()  / 1024));
    configLoad();
    return true;
}

// ── Load (internal) ───────────────────────────────────────────
static bool configLoad() {
    File f = LittleFS.open(PATH, "r");
    if (!f) {
        ESP_LOGW(TAG, "config.json not found — using defaults");
        return false;
    }
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) {
        ESP_LOGE(TAG, "JSON parse error: %s", err.c_str());
        return false;
    }
    configFromJson(doc);
    ESP_LOGI(TAG, "config loaded  wifi='%s'  fnc='%s'  mapping=%d",
             s_cfg.wifi.ssid.c_str(), s_cfg.fluidnc.host.c_str(), s_cfg.mappingCount);
    return true;
}

// ── Save ──────────────────────────────────────────────────────
bool configSave() {
    JsonDocument doc;
    configToJson(doc);

    File f = LittleFS.open(PATH, "w");
    if (!f) { ESP_LOGE(TAG, "failed to open config.json for write"); return false; }
    size_t written = serializeJson(doc, f);
    f.close();
    if (written == 0) { ESP_LOGE(TAG, "configSave: 0 bytes written"); return false; }

    ESP_LOGI(TAG, "config saved (%u bytes)  wifi='%s'  fnc='%s'  mapping=%d",
             written, s_cfg.wifi.ssid.c_str(), s_cfg.fluidnc.host.c_str(), s_cfg.mappingCount);
    return true;
}

AppConfig& configGet() { return s_cfg; }
