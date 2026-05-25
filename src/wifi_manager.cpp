#include "wifi_manager.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <esp_log.h>

static const char* TAG = "WIFI";
static constexpr uint32_t CONNECT_TIMEOUT_MS = 15000;

static WifiState s_state     = WifiState::INIT;
static String    s_staSsid   = "";
static String    s_staPass   = "";
static uint32_t  s_connAt    = 0;
static bool      s_mdnsDone  = false;

// Deferred reconfiguration (requested from WS/HTTP callback)
static volatile bool s_reconfigPending = false;
static String        s_newSsid = "";
static String        s_newPass = "";

// ── Internal ──────────────────────────────────────────────────
static void beginSta() {
    ESP_LOGI(TAG, "STA connecting → '%s'", s_staSsid.c_str());
    WiFi.begin(s_staSsid.c_str(), s_staPass.c_str());
    s_state  = WifiState::CONNECTING;
    s_connAt = millis();
}

static void doReconfigure() {
    s_staSsid  = s_newSsid;
    s_staPass  = s_newPass;
    s_mdnsDone = false;
    WiFi.disconnect(false, true);
    delay(50);
    if (s_staSsid.length() > 0) {
        beginSta();
    } else {
        s_state = WifiState::AP_ONLY;
        ESP_LOGW(TAG, "STA credentials cleared — AP only");
    }
}

// ── Public API ────────────────────────────────────────────────
void wifiInit(const char* apSsid, const char* apPass,
              const char* staSsid, const char* staPass,
              const char* hostname) {
    WiFi.mode(WIFI_AP_STA);
    WiFi.setHostname(hostname);

    // AP always active
    const char* pass = (apPass && strlen(apPass) >= 8) ? apPass : nullptr;
    WiFi.softAP(apSsid, pass);
    ESP_LOGI(TAG, "AP  SSID='%s'  IP=%s", apSsid,
             WiFi.softAPIP().toString().c_str());

    s_staSsid = staSsid ? staSsid : "";
    s_staPass = staPass ? staPass : "";

    if (s_staSsid.length() > 0) {
        beginSta();
    } else {
        ESP_LOGW(TAG, "no STA credentials — AP only");
        s_state = WifiState::AP_ONLY;
    }
}

void wifiUpdate() {
    // Deferred reconnection requested via wifiRequestReconfigure()
    if (s_reconfigPending) {
        s_reconfigPending = false;
        doReconfigure();
        return;
    }

    if (s_state == WifiState::CONNECTING) {
        if (WiFi.status() == WL_CONNECTED) {
            s_state = WifiState::STA_CONNECTED;
            ESP_LOGI(TAG, "STA connected  IP=%s",
                     WiFi.localIP().toString().c_str());
            if (!s_mdnsDone) {
                if (MDNS.begin(WiFi.getHostname())) {
                    MDNS.addService("http", "tcp", 80);
                    ESP_LOGI(TAG, "mDNS: http://%s.local", WiFi.getHostname());
                }
                s_mdnsDone = true;
            }
        } else if (millis() - s_connAt > CONNECT_TIMEOUT_MS) {
            ESP_LOGW(TAG, "STA timeout → AP only");
            WiFi.disconnect(false, true);
            s_state = WifiState::AP_ONLY;
        }
    } else if (s_state == WifiState::STA_CONNECTED) {
        if (WiFi.status() != WL_CONNECTED) {
            ESP_LOGW(TAG, "STA lost — reconnecting");
            beginSta();
        }
    }
}

void wifiRequestReconfigure(const char* ssid, const char* pass) {
    s_newSsid = ssid ? ssid : "";
    s_newPass = pass ? pass : "";
    s_reconfigPending = true;  // executed on next wifiUpdate()
}

WifiState wifiGetState() { return s_state; }
String    wifiStaIP()    { return WiFi.localIP().toString(); }
String    wifiApIP()     { return WiFi.softAPIP().toString(); }
