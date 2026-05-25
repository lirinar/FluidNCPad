#pragma once
/**
 * pad_controller.h — HID → FluidNC + LED orchestrator
 *
 * Centralises all "key press → action" logic:
 *   - Mapping resolution (mappingResolve, called once per event)
 *   - Dispatch ONCE / STEP / CONT to fncClient
 *   - Track the continuous jog key (s_contKey) for JogCancel
 *   - Flash LED KEY_PRESS on mapped key press
 *   - Observe fncClientState() → LED FNC (Idle/Run/Jog/Alarm…)
 *   - Periodic WebSocket status broadcast (500 ms)
 *
 * padControllerHandle() : call for each HidEvent from usbHidPoll().
 * padControllerUpdate()  : call from loop(), drives LED + WS status.
 */

#include "usb_hid.h"   // HidEvent

void padControllerHandle(const HidEvent& ev);
void padControllerUpdate();
