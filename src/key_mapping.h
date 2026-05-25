#pragma once
/**
 * key_mapping.h — HID keycode → FluidNC action resolution
 *
 * Returns a fully populated KeyAction with all fields set
 * according to the mode (ONCE / STEP / CONT).  found=false if no
 * entry matches the keycode+modifier.
 */

#include "common_types.h"   // KeyAction, CmdMode

KeyAction mappingResolve(uint8_t keycode, uint8_t modifier = 0);
