#pragma once
/**
 * config_store.h — JSON persistence on LittleFS (/config.json)
 *
 * configInit()  → must be called first in setup()
 * configGet()   → reference to the current config (direct read/write)
 * configSave()  → persist to LittleFS
 */

#include <Arduino.h>
#include <ArduinoJson.h>
#include "common_types.h"   // CmdMode

// ── Config structures ─────────────────────────────────────────

struct ModuleConfig {
    bool    ledEnabled    = true;
    uint8_t ledBrightness = 20;
    int8_t  ledPin        = 48;
    String  hostname      = "fluidncpad";
    String  apSsid        = "FluidNCPad";
    String  apPass        = "";
};

struct WifiConfig {
    String ssid     = "";
    String password = "";
};

struct FluidNCConfig {
    String   host         = "";
    uint16_t port         = 80;
    uint16_t pollInterval = 500;   // ms between '?' polls (0 = off)
};

struct ControllerConfig {
    uint16_t vidFilter = 0;
    uint16_t pidFilter = 0;
};

struct MappingEntry {
    uint8_t  keycode  = 0;
    uint8_t  modifier = 0;
    CmdMode  mode     = CmdMode::ONCE;

    // ONCE : raw command (GCode, $H, realtime "\x85"…)
    String   command  = "";

    // STEP / CONT : jog parameters
    char     axis     = 'X';   // X Y Z A B C
    int8_t   dir      = 1;     // +1 or -1
    float    step     = 1.0f;  // mm — STEP only
    uint32_t feed     = 1000;  // mm/min
};

struct AppConfig {
    ModuleConfig     module;
    WifiConfig       wifi;
    FluidNCConfig    fluidnc;
    ControllerConfig controller;

    static constexpr int MAX_MAPPING = 32;
    MappingEntry mapping[MAX_MAPPING];
    int          mappingCount = 0;
};

// ── Public API ────────────────────────────────────────────────

bool       configInit();   // calls configLoad() internally
bool       configSave();
AppConfig& configGet();

void configFromJson(JsonDocument& doc);
void configToJson  (JsonDocument& doc);
