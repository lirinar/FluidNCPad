#pragma once
/**
 * common_types.h — Shared domain types across modules
 *
 * Kept separate from config_store.h so business modules
 * (key_mapping, fnc_client, pad_controller, web_portal) don't have
 * to pull in the persistence layer (ArduinoJson, LittleFS).
 */

#include <Arduino.h>

// ── Mapped command mode ────────────────────────────────────────
enum class CmdMode : uint8_t {
    ONCE,   // Standard command (GCode, $H, realtime auto-detected)
    STEP,   // Incremental jog — $J= with multiplicative coalescing
    CONT,   // Continuous jog  — $J= large distance, cancelled on KEY_UP
};

// ── Current FluidNC state (published by fnc_client) ───────────
enum class FncState : uint8_t {
    DISCONNECTED,   // no WebSocket connection
    IDLE,           // Idle  — ready
    RUN,            // Run   — job in progress
    JOG,            // Jog   — jog active
    HOLD,           // Hold or Door — paused / safety
    HOME,           // Homing
    ALARM,          // Alarm
};

// ── Resolved action from key mapping ──────────────────────────
struct KeyAction {
    bool     found   = false;
    CmdMode  mode    = CmdMode::ONCE;
    String   command = "";       // ONCE
    char     axis    = 'X';     // STEP / CONT
    int8_t   dir     = 1;       // STEP / CONT  (+1 or -1)
    float    step    = 1.0f;    // STEP (mm)
    uint32_t feed    = 1000;    // STEP / CONT (mm/min)
};
