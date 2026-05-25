#include "led_status.h"

// ── Internal state ─────────────────────────────────────────────
static int8_t    s_pin        = -1;
static LedState  s_state      = LedState::BOOT;
static LedState  s_lastWrite  = (LedState)0xFF;  // force first render
static LedState  s_baseState  = LedState::WAIT_HID; // state before KEY_PRESS
static uint32_t  s_blinkMs    = 0;
static bool      s_blinkOn    = false;
static uint32_t  s_flashEnd   = 0;
static uint8_t   s_errPhase   = 0;   // ERR_CONFIG blink phase (1-7)
static uint8_t   s_brightness = 20;
static bool      s_enabled    = true;

// ── Color helpers ──────────────────────────────────────────────
static inline void ledWrite(uint8_t r, uint8_t g, uint8_t b) {
    if (s_pin < 0) return;
    if (!s_enabled) { neopixelWrite(s_pin, 0, 0, 0); return; }
    neopixelWrite(s_pin, r, g, b);
}
static inline void ledOff()    { if (s_pin >= 0) neopixelWrite(s_pin, 0, 0, 0); }
static inline void ledWhite()  { ledWrite(s_brightness, s_brightness, s_brightness); }
static inline void ledBlue()   { ledWrite(0, 0, s_brightness); }
static inline void ledCyan()   { ledWrite(0, s_brightness, s_brightness); }
static inline void ledGreen()  { ledWrite(0, s_brightness, 0); }
static inline void ledYellow() { ledWrite(s_brightness, s_brightness, 0); }
static inline void ledOrange() { ledWrite(s_brightness, s_brightness >> 2, 0); }
static inline void ledRed()    { ledWrite(s_brightness, 0, 0); }

// ── Public API ─────────────────────────────────────────────────
void ledInit(int8_t pin) {
    s_pin   = pin;
    s_state = LedState::BOOT;
    ledOff();
}

void ledSetEnabled(bool enabled) {
    s_enabled   = enabled;
    s_lastWrite = (LedState)0xFF;
    if (!enabled) ledOff();
}

void ledSetBrightness(uint8_t brightness) {
    s_brightness = brightness ? brightness : 1;
    s_lastWrite  = (LedState)0xFF;
}

void ledSetState(LedState state) {
    if (state == LedState::KEY_PRESS) {
        // Transient overlay: save current state (unless already flashing)
        if (s_state != LedState::KEY_PRESS) {
            s_baseState = s_state;
        }
        s_flashEnd  = millis() + 100;
        s_state     = LedState::KEY_PRESS;
        s_lastWrite = (LedState)0xFF;
        return;
    }
    if (s_state != state) {
        s_state     = state;
        s_lastWrite = (LedState)0xFF;
        s_blinkMs   = 0;
        s_blinkOn   = false;
        s_errPhase  = 0;
    }
}

void ledUpdate() {
    uint32_t now = millis();

    // KEY_PRESS: return to base state after flash
    if (s_state == LedState::KEY_PRESS && now >= s_flashEnd) {
        s_state     = s_baseState;
        s_lastWrite = (LedState)0xFF;
        s_blinkMs   = 0;
        s_blinkOn   = false;
    }

    switch (s_state) {

        case LedState::BOOT:
            if (s_lastWrite != s_state) { ledWhite(); s_lastWrite = s_state; }
            break;

        // ── Waiting for HID: blue slow blink 500 ms ───────────
        case LedState::WAIT_HID:
            if (now - s_blinkMs >= 500) {
                s_blinkMs = now;
                s_blinkOn = !s_blinkOn;
                s_blinkOn ? ledBlue() : ledOff();
            }
            break;

        // ── Waiting for FNC: cyan slow blink 500 ms ───────────
        case LedState::WAIT_FNC:
            if (now - s_blinkMs >= 500) {
                s_blinkMs = now;
                s_blinkOn = !s_blinkOn;
                s_blinkOn ? ledCyan() : ledOff();
            }
            break;

        // ── FluidNC states ─────────────────────────────────────
        case LedState::FNC_IDLE:
            if (s_lastWrite != s_state) { ledGreen(); s_lastWrite = s_state; }
            break;

        case LedState::FNC_RUN:
            if (s_lastWrite != s_state) { ledBlue(); s_lastWrite = s_state; }
            break;

        case LedState::FNC_JOG:   // fast pulse 150 ms
            if (now - s_blinkMs >= 150) {
                s_blinkMs = now;
                s_blinkOn = !s_blinkOn;
                s_blinkOn ? ledBlue() : ledOff();
            }
            break;

        case LedState::FNC_HOLD:  // orange blink 600 ms
            if (now - s_blinkMs >= 600) {
                s_blinkMs = now;
                s_blinkOn = !s_blinkOn;
                s_blinkOn ? ledOrange() : ledOff();
            }
            break;

        case LedState::FNC_HOME:  // white blink 250 ms
            if (now - s_blinkMs >= 250) {
                s_blinkMs = now;
                s_blinkOn = !s_blinkOn;
                s_blinkOn ? ledWhite() : ledOff();
            }
            break;

        case LedState::FNC_ALARM: // red blink 200 ms
            if (now - s_blinkMs >= 200) {
                s_blinkMs = now;
                s_blinkOn = !s_blinkOn;
                s_blinkOn ? ledRed() : ledOff();
            }
            break;

        // ── Key flash: yellow 100 ms ───────────────────────────
        case LedState::KEY_PRESS:
            if (s_lastWrite != s_state) { ledYellow(); s_lastWrite = s_state; }
            break;

        // ── Config error: 3× blink 150 ms + 1 s off, loops ───
        case LedState::ERR_CONFIG: {
            // Phases 1-6: half-cycles 150 ms (odd=red, even=off)
            // Phase 7   : pause 1000 ms
            if (s_lastWrite != s_state) {
                s_errPhase  = 1;
                s_blinkMs   = now;
                s_lastWrite = s_state;
                ledRed();
                break;
            }
            uint32_t interval = (s_errPhase <= 6) ? 150u : 1000u;
            if (now - s_blinkMs >= interval) {
                s_blinkMs = now;
                if (++s_errPhase > 7) {
                    // New cycle
                    s_errPhase = 1;
                    ledRed();
                } else if (s_errPhase <= 6) {
                    (s_errPhase % 2 == 1) ? ledRed() : ledOff();
                } else {
                    ledOff(); // phase 7 = pause
                }
            }
            break;
        }
    }
}
