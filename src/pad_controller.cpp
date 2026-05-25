#include "pad_controller.h"
#include "key_mapping.h"    // mappingResolve, KeyAction
#include "fnc_client.h"     // fncClientSend/JogStep/JogCont/Realtime/State/Connected
#include "led_status.h"     // LedState, ledSetState
#include "web_portal.h"     // webPortalNotifyKey, webPortalIsEditMode, webPortalBroadcastStatus
#include <esp_log.h>

static const char* TAG = "PAD";

// ── Active continuous jog ──────────────────────────────────────
static uint8_t  s_contKey = 0;
static uint8_t  s_contMod = 0;

// ── FNC state tracking for LED (polled from fncClientState()) ─
static FncState s_lastFncState = FncState::DISCONNECTED;

// ── WebSocket status broadcast timer ──────────────────────────
static uint32_t s_statusAt = 0;

// ── Keycode → ASCII label (serial debug) ──────────────────────
static const char* keycodeLabel(uint8_t kc) {
    switch (kc) {
        case 0x53: return "NumLock";
        case 0x54: return "KP /";
        case 0x55: return "KP *";
        case 0x56: return "KP -";
        case 0x57: return "KP +";
        case 0x58: return "KP Enter";
        case 0x59: return "KP 1";   case 0x5A: return "KP 2";   case 0x5B: return "KP 3";
        case 0x5C: return "KP 4";   case 0x5D: return "KP 5";   case 0x5E: return "KP 6";
        case 0x5F: return "KP 7";   case 0x60: return "KP 8";   case 0x61: return "KP 9";
        case 0x62: return "KP 0";   case 0x63: return "KP .";
        case 0x04: return "A";      case 0x05: return "B";      case 0x06: return "C";
        case 0x28: return "Enter";  case 0x29: return "Esc";    case 0x2A: return "Bksp";
        case 0x2B: return "Tab";    case 0x2C: return "Space";
        default: { static char buf[8]; snprintf(buf, 8, "[%02X]", kc); return buf; }
    }
}

// ── LED driven by FNC state ────────────────────────────────────
static void applyFncStateLed(FncState st) {
    switch (st) {
        case FncState::DISCONNECTED: ledSetState(LedState::WAIT_FNC);  break;
        case FncState::IDLE:         ledSetState(LedState::FNC_IDLE);  break;
        case FncState::RUN:          ledSetState(LedState::FNC_RUN);   break;
        case FncState::JOG:          ledSetState(LedState::FNC_JOG);   break;
        case FncState::HOLD:         ledSetState(LedState::FNC_HOLD);  break;
        case FncState::HOME:         ledSetState(LedState::FNC_HOME);  break;
        case FncState::ALARM:        ledSetState(LedState::FNC_ALARM); break;
    }
}

// ── padControllerHandle : dispatch a HID event ─────────────────
void padControllerHandle(const HidEvent& ev) {
    switch (ev.type) {

        case HidEvent::Type::CONNECTED:
            if (ev.vid == 0x1189 && (ev.pid == 0x8840 || ev.pid == 0x8842)) {
                ESP_LOGI(TAG, "BRIMFORD connected VID=%04X PID=%04X", ev.vid, ev.pid);
            } else {
                ESP_LOGW(TAG, "HID device VID=%04X PID=%04X", ev.vid, ev.pid);
            }
            // LED reflects current FNC state (may already be connected)
            ledSetState(fncClientConnected() ? LedState::FNC_IDLE : LedState::WAIT_FNC);
            webPortalBroadcastStatus();
            break;

        case HidEvent::Type::DISCONNECTED:
            ESP_LOGI(TAG, "HID device disconnected");
            s_contKey = s_contMod = 0;   // cancel any active continuous jog
            ledSetState(LedState::WAIT_HID);
            webPortalBroadcastStatus();
            break;

        case HidEvent::Type::KEY_DOWN: {
            ESP_LOGI(TAG, "KEY DOWN  %s (0x%02X)  mod=0x%02X",
                     keycodeLabel(ev.keycode), ev.keycode, ev.modifier);

            // Single resolution — result shared with webPortalNotifyKey
            KeyAction a = mappingResolve(ev.keycode, ev.modifier);
            webPortalNotifyKey(ev.keycode, true, ev.modifier, a.found ? &a : nullptr);

            if (!webPortalIsEditMode() && a.found) {
                switch (a.mode) {
                    case CmdMode::ONCE:
                        ESP_LOGI(TAG, "CMD once → %s", a.command.c_str());
                        fncClientSend(a.command);
                        break;
                    case CmdMode::STEP:
                        ESP_LOGI(TAG, "CMD step %c%+.3f F%u",
                                 a.axis, (double)((float)a.dir * a.step), a.feed);
                        fncClientJogStep(a.axis, a.dir, a.step, a.feed);
                        break;
                    case CmdMode::CONT:
                        ESP_LOGI(TAG, "CMD cont %c%+d F%u", a.axis, a.dir, a.feed);
                        if (fncClientJogCont(a.axis, a.dir, a.feed)) {
                            s_contKey = ev.keycode;
                            s_contMod = ev.modifier;
                        }
                        break;
                }
                ledSetState(LedState::KEY_PRESS);
            }
            break;
        }

        case HidEvent::Type::KEY_UP:
            ESP_LOGI(TAG, "KEY UP    %s (0x%02X)",
                     keycodeLabel(ev.keycode), ev.keycode);
            webPortalNotifyKey(ev.keycode, false, ev.modifier);
            if (ev.keycode == s_contKey && ev.modifier == s_contMod) {
                fncClientRealtime(0x85);   // JogCancel
                ESP_LOGI(TAG, "cont jog cancel");
                s_contKey = s_contMod = 0;
            }
            break;

        case HidEvent::Type::MODIFIER:
            ESP_LOGD(TAG, "MOD  0x%02X", ev.modifier);
            webPortalNotifyKey(0, false, ev.modifier);
            break;

        default:
            break;
    }
}

// ── padControllerUpdate : periodic tasks ──────────────────────
void padControllerUpdate() {
    // Observe fncClientState() and propagate to LED on change.
    // Do not touch LED if HID is not connected (WAIT_HID takes priority).
    FncState curFnc = fncClientState();
    if (curFnc != s_lastFncState) {
        s_lastFncState = curFnc;
        if (usbHidConnected()) {
            applyFncStateLed(curFnc);
        }
    }

    // Broadcast WebSocket status every 500 ms
    uint32_t now = millis();
    if (now - s_statusAt >= 500) {
        s_statusAt = now;
        webPortalBroadcastStatus();
    }
}
