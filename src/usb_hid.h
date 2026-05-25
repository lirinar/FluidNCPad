#pragma once
/**
 * usb_hid.h — USB Host HID (ESP-IDF usb_host.h)
 *
 * Runs on core 0 (usbTask). Shared data between core 0 and core 1
 * is protected by portMUX. Call usbHidPoll() from loop().
 *
 * Modifier byte (HID standard):
 *   bit 0 = L-Ctrl   bit 1 = L-Shift   bit 2 = L-Alt   bit 3 = L-GUI
 *   bit 4 = R-Ctrl   bit 5 = R-Shift   bit 6 = R-Alt   bit 7 = R-GUI
 */

#include <Arduino.h>

// ── HID Event ──────────────────────────────────────────────────
struct HidEvent {
    enum class Type : uint8_t {
        NONE, CONNECTED, DISCONNECTED, KEY_DOWN, KEY_UP, MODIFIER
    } type;
    uint8_t  keycode;
    uint8_t  modifier;   // simultaneous modifier bitmask
    uint16_t vid;
    uint16_t pid;
    uint8_t  kro;        // Key Rollover — max simultaneous keys (CONNECTED only)
};

// ── Public API ─────────────────────────────────────────────────
void    usbHidInit();
bool    usbHidPoll(HidEvent& ev);
bool    usbHidConnected();
uint8_t usbHidKro();     // 0 if not connected

// Optional filter: if non-zero, only devices matching this VID/PID
// are accepted.  0 = accept all (default).
// Must be called before usbHidInit() in setup().
void    usbHidSetFilter(uint16_t vid, uint16_t pid);
