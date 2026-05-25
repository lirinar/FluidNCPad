#pragma once
/**
 * wifi_manager.h — Concurrent AP + STA
 *
 * AP  : always active → portal reachable at 192.168.4.1
 * STA : optional → same network as FluidNC
 *
 * wifiUpdate() must be called from loop().
 * wifiRequestReconfigure() is thread-safe: reconnection is
 * deferred and executed from loop() to avoid conflicts with
 * AsyncWebServer callbacks.
 */

#include <Arduino.h>

enum class WifiState { INIT, CONNECTING, STA_CONNECTED, AP_ONLY };

void      wifiInit(const char* apSsid, const char* apPass,
                   const char* staSsid, const char* staPass,
                   const char* hostname);
void      wifiUpdate();                                         // call from loop()
void      wifiRequestReconfigure(const char* ssid, const char* pass); // thread-safe, deferred
WifiState wifiGetState();
String    wifiStaIP();
String    wifiApIP();
