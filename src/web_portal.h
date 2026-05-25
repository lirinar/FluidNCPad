#pragma once
/**
 * web_portal.h — AsyncWebServer HTTP + WebSocket
 *
 * Accessible via:
 *   http://192.168.4.1        (AP — always available)
 *   http://<sta-ip>           (STA — when connected)
 *   http://fluidncpad.local   (mDNS — when STA connected)
 *
 * webPortalNotifyKey() receives the KeyAction already resolved by
 * pad_controller — the portal does not re-resolve the mapping.
 */

#include <Arduino.h>
#include "common_types.h"   // KeyAction

void webPortalInit();
void webPortalBroadcastStatus();
void webPortalBroadcastFncLine(const String& line);

// kc == 0 → modifier-only event (type "modifier" in WS)
// action  → null if key is not mapped
void webPortalNotifyKey(uint8_t keycode, bool down, uint8_t modifier = 0,
                        const KeyAction* action = nullptr);

bool webPortalIsEditMode();   // true = edit mode active (FNC blocked)
