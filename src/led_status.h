#pragma once
/**
 * led_status.h — Visual indicator via WS2812
 *
 * ┌─────────────┬────────┬──────────────────────────────────────────────┐
 * │ State       │ Color  │ Pattern                                      │
 * ├─────────────┼────────┼──────────────────────────────────────────────┤
 * │ BOOT        │ White  │ Solid brief at startup                       │
 * │ WAIT_HID    │ Blue   │ Slow blink 500 ms — no HID device            │
 * │ WAIT_FNC    │ Cyan   │ Slow blink 500 ms — FluidNC unreachable      │
 * │ FNC_IDLE    │ Green  │ Solid — ready                                │
 * │ FNC_RUN     │ Blue   │ Solid — job in progress                      │
 * │ FNC_JOG     │ Blue   │ Fast pulse 150 ms — jog active               │
 * │ FNC_HOLD    │ Orange │ Blink 600 ms — feed hold / safety door       │
 * │ FNC_HOME    │ White  │ Blink 250 ms — homing                        │
 * │ FNC_ALARM   │ Red    │ Blink 200 ms — FluidNC alarm                 │
 * │ KEY_PRESS   │ Yellow │ Flash 100 ms → returns to previous state     │
 * │ ERR_CONFIG  │ Red    │ 3× blink 150 ms + 1 s off, loops             │
 * └─────────────┴────────┴──────────────────────────────────────────────┘
 *
 * ledInit(pin) : pin = GPIO number, -1 = no LED (all calls are no-ops)
 */

#include <Arduino.h>

enum class LedState : uint8_t {
    BOOT,
    WAIT_HID,
    WAIT_FNC,
    FNC_IDLE,
    FNC_RUN,
    FNC_JOG,
    FNC_HOLD,
    FNC_HOME,
    FNC_ALARM,
    KEY_PRESS,
    ERR_CONFIG,
};

void ledInit(int8_t pin);                  // -1 = disabled
void ledSetState(LedState state);
void ledSetEnabled(bool enabled);          // on/off from the portal
void ledSetBrightness(uint8_t brightness); // 1-255 from the portal
void ledUpdate();                          // call from loop()
