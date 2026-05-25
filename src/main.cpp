/**
 * FluidNCPad — YD-ESP32-S3
 *
 * USB Host → HID → key mapping → FluidNC commands
 * WiFi AP+STA + web configuration portal
 *
 * Portal: http://192.168.4.1  |  http://fluidncpad.local (mDNS)
 *
 * Orchestration HID→FNC→LED : voir pad_controller.cpp
 */

#include <Arduino.h>
#include <esp_log.h>
#include "config_store.h"
#include "wifi_manager.h"
#include "led_status.h"
#include "usb_hid.h"
#include "web_portal.h"
#include "fnc_client.h"
#include "pad_controller.h"

static const char* TAG = "MAIN";

// ── Setup ──────────────────────────────────────────────────────
void setup() {
    Serial0.begin(115200);
    delay(500);
    ESP_LOGI(TAG, "FluidNCPad boot");

    // Config (LittleFS + JSON)
    bool cfgOk = configInit();
    AppConfig& cfg = configGet();

    // LED
    ledInit(cfg.module.ledPin);
    ledSetEnabled(cfg.module.ledEnabled);
    ledSetBrightness(cfg.module.ledBrightness);
    ledSetState(cfgOk ? LedState::BOOT : LedState::ERR_CONFIG);
    delay(300);

    // WiFi AP+STA
    wifiInit(cfg.module.apSsid.c_str(),
             cfg.module.apPass.c_str(),
             cfg.wifi.ssid.c_str(),
             cfg.wifi.password.c_str(),
             cfg.module.hostname.c_str());

    // Web portal
    webPortalInit();

    // FluidNC client
    fncClientInit();

    // USB HID — filtre VID/PID optionnel, puis init
    usbHidSetFilter(cfg.controller.vidFilter, cfg.controller.pidFilter);
    ledSetState(LedState::WAIT_HID);
    usbHidInit();

    ESP_LOGI(TAG, "Ready. AP: 192.168.4.1  hostname: %s",
             cfg.module.hostname.c_str());
}

// ── Loop ───────────────────────────────────────────────────────
void loop() {
    wifiUpdate();
    fncClientUpdate();

    HidEvent ev;
    if (usbHidPoll(ev)) padControllerHandle(ev);

    padControllerUpdate();
    ledUpdate();
}
