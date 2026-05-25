#include "usb_hid.h"
#include <usb/usb_host.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>

static const char* TAG = "USB_HID";

// ── VID/PID filter (0 = accept all) ───────────────────────────
static uint16_t s_filterVid = 0;
static uint16_t s_filterPid = 0;

// ── Internal state ─────────────────────────────────────────────
static usb_host_client_handle_t s_client    = nullptr;
static usb_device_handle_t      s_device    = nullptr;
static usb_transfer_t*          s_xfer      = nullptr;
static volatile bool            s_ready     = false;
static volatile bool            s_connected = false;

// Event variables — protected by portMUX (core 0 ↔ core 1)
static portMUX_TYPE      s_mux     = portMUX_INITIALIZER_UNLOCKED;
static volatile uint8_t  s_kc      = 0;
static volatile bool     s_dn      = false;
static volatile bool     s_newKey  = false;
static volatile bool     s_connEv  = false;
static volatile bool     s_connVal = false;
static volatile uint16_t s_vid     = 0;
static volatile uint16_t s_pid     = 0;
static volatile uint8_t  s_mod     = 0;   // current modifier byte
static volatile bool     s_modEv   = false; // modifier-only change
static volatile uint8_t  s_kro     = 0;   // Key Rollover detected
static uint8_t           s_ifNum   = 0;   // claimed interface → must release before close

// Forward declarations
static void onReceive(usb_transfer_t* xfer);
static void processConfig(const usb_config_desc_t* cfg);
static void clientEventCb(const usb_host_client_event_msg_t* msg, void*);

// ── HID SET_IDLE ───────────────────────────────────────────────
// Ask the device to send reports only on change.
// Required by report-protocol devices. Backward-compatible with boot-protocol.
static void onCtrlDone(usb_transfer_t* t) { usb_host_transfer_free(t); }

static void sendSetIdle(uint8_t iface) {
    usb_transfer_t* ctrl;
    if (usb_host_transfer_alloc(8, 0, &ctrl) != ESP_OK) return;
    ctrl->device_handle    = s_device;
    ctrl->bEndpointAddress = 0;           // EP0 = control
    ctrl->callback         = onCtrlDone;
    ctrl->context          = nullptr;
    ctrl->num_bytes        = 8;
    ctrl->data_buffer[0]   = 0x21;        // bmRequestType: Host→Device, Class, Interface
    ctrl->data_buffer[1]   = 0x0A;        // bRequest: SET_IDLE
    ctrl->data_buffer[2]   = 0x00;        // wValue lo: Report ID=0 (all)
    ctrl->data_buffer[3]   = 0x00;        // wValue hi: Duration=0 (on change)
    ctrl->data_buffer[4]   = iface;       // wIndex lo: interface number
    ctrl->data_buffer[5]   = 0x00;
    ctrl->data_buffer[6]   = 0x00;
    ctrl->data_buffer[7]   = 0x00;
    usb_host_transfer_submit_control(s_client, ctrl);
}

// ── USB Task (core 0) ──────────────────────────────────────────
static void usbTask(void*) {
    uint32_t flags = 0;
    for (;;) {
        usb_host_lib_handle_events(1, &flags);
        usb_host_client_handle_events(s_client, 1);
    }
}

// ── HID report receive callback ───────────────────────────────
static void onReceive(usb_transfer_t* xfer) {
    if (xfer->status == 0 && xfer->actual_num_bytes >= 3) {
        // Report ID: 9+ bytes → [reportID, modifier, reserved, kc...]
        //            8  bytes → [modifier, reserved, kc...]  (boot protocol)
        uint8_t offset = (xfer->actual_num_bytes >= 9) ? 1 : 0;
        uint8_t mod = xfer->data_buffer[0 + offset];
        uint8_t kc  = xfer->data_buffer[2 + offset];

        // KRO = number of keycodes in the report (computed once)
        uint8_t kro = (offset == 1)
            ? (uint8_t)(xfer->actual_num_bytes - 3)   // report: id+mod+rsvd = 3
            : (uint8_t)(xfer->actual_num_bytes - 2);  // boot:   mod+rsvd    = 2

        portENTER_CRITICAL(&s_mux);
        if (s_kro == 0) s_kro = kro;   // capture on first report

        bool kcChanged  = (kc  != s_kc);
        bool modChanged = (mod != s_mod);
        s_mod = mod;
        if (kcChanged) {
            s_kc     = kc;
            s_dn     = (kc != 0);
            s_newKey = true;
        } else if (modChanged) {
            s_modEv = true;             // modifier-only (no regular key)
        }
        portEXIT_CRITICAL(&s_mux);
    }
    if (s_ready) usb_host_transfer_submit(xfer);
}

// ── Connect / disconnect callback ─────────────────────────────
static void clientEventCb(const usb_host_client_event_msg_t* msg, void*) {
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        usb_host_device_open(s_client, msg->new_dev.address, &s_device);

        uint16_t vid = 0, pid = 0;
        const usb_device_desc_t* dev_desc;
        if (usb_host_get_device_descriptor(s_device, &dev_desc) == ESP_OK) {
            vid = dev_desc->idVendor;
            pid = dev_desc->idProduct;
        }
        ESP_LOGI(TAG, "device connected VID=%04X PID=%04X", vid, pid);

        // VID/PID filter: reject if not matching (0 = accept all)
        if ((s_filterVid && vid != s_filterVid) ||
            (s_filterPid && pid != s_filterPid)) {
            ESP_LOGW(TAG, "VID/PID filter mismatch — ignoring device");
            usb_host_device_close(s_client, s_device);
            s_device = nullptr;
            return;
        }

        const usb_config_desc_t* cfg = nullptr;
        if (usb_host_get_active_config_descriptor(s_device, &cfg) == ESP_OK && cfg) {
            processConfig(cfg);
        } else {
            ESP_LOGE(TAG, "config descriptor unavailable");
        }

        portENTER_CRITICAL(&s_mux);
        s_vid    = vid;
        s_pid    = pid;
        s_connEv = true; s_connVal = true;
        portEXIT_CRITICAL(&s_mux);
        s_connected = true;

    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        s_ready = false; s_connected = false;
        if (s_xfer) { usb_host_transfer_free(s_xfer); s_xfer = nullptr; }
        usb_host_interface_release(s_client, s_device, s_ifNum);
        usb_host_device_close(s_client, s_device);
        s_device = nullptr;
        portENTER_CRITICAL(&s_mux);
        s_kc=0; s_dn=false; s_newKey=false;
        s_mod=0; s_modEv=false; s_kro=0;
        s_connEv=true; s_connVal=false;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "device disconnected");
    }
}

// ── Walk config descriptor → best HID IN endpoint ─────────────
// Strategy: collect all HID IN interrupt candidates,
// keep the one with the smallest maxPkt (keyboard < config/vendor).
static void processConfig(const usb_config_desc_t* cfg) {
    const uint8_t* p   = cfg->val;
    uint16_t       tot = cfg->wTotalLength;

    struct Candidate {
        uint8_t  ifNum, altSet, epAddr;
        uint16_t maxPkt;
        bool     valid;
    };
    static const int MAX_CAND = 4;
    Candidate cands[MAX_CAND] = {};
    int numCand = 0;

    // Pass 1: collect candidates
    uint16_t i = 0;
    while (i < tot) {
        uint8_t len  = p[i];
        if (len < 2 || i + len > tot) break;
        uint8_t dType = p[i + 1];

        if (dType == 0x04 && len >= 9 && numCand < MAX_CAND) {
            uint8_t ifNum   = p[i + 2];
            uint8_t altSet  = p[i + 3];
            uint8_t ifClass = p[i + 5];

            if (ifClass == 0x03) {  // HID
                uint16_t j = i + len;
                while (j < tot) {
                    uint8_t elen = p[j];
                    if (elen < 2 || j + elen > tot) break;
                    if (p[j + 1] == 0x04) break;  // next interface
                    if (p[j + 1] == 0x05 && elen >= 7) {
                        uint8_t  ep     = p[j + 2];
                        uint8_t  attr   = p[j + 3];
                        uint16_t maxPkt = p[j + 4] | (uint16_t)(p[j + 5] << 8);
                        if ((ep & 0x80) && (attr & 0x03) == 0x03) {  // IN + Interrupt
                            cands[numCand++] = {ifNum, altSet, ep, maxPkt, true};
                            break;
                        }
                    }
                    j += elen;
                }
            }
        }
        i += len;
    }

    if (numCand == 0) {
        ESP_LOGW(TAG, "no HID IN interrupt endpoint found");
        return;
    }

    // Pass 2: prefer smallest maxPkt
    int best = 0;
    for (int k = 1; k < numCand; k++) {
        if (cands[k].maxPkt < cands[best].maxPkt) best = k;
    }
    Candidate& c = cands[best];
    ESP_LOGI(TAG, "HID iface=%d EP=0x%02X maxPkt=%d (%d candidate(s))",
             c.ifNum, c.epAddr, c.maxPkt, numCand);

    s_ifNum = c.ifNum;
    esp_err_t err = usb_host_interface_claim(s_client, s_device, c.ifNum, c.altSet);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claim iface %d failed (0x%x)", c.ifNum, err);
        return;
    }

    sendSetIdle(c.ifNum);

    uint16_t pktSize = (c.maxPkt == 0 || c.maxPkt > 64) ? 16 : c.maxPkt;
    if (usb_host_transfer_alloc(pktSize, 0, &s_xfer) == ESP_OK && s_xfer) {
        s_xfer->device_handle    = s_device;
        s_xfer->bEndpointAddress = c.epAddr;
        s_xfer->callback         = onReceive;
        s_xfer->context          = nullptr;
        s_xfer->num_bytes        = pktSize;
        s_ready = true;
        if (usb_host_transfer_submit(s_xfer) != ESP_OK) {
            ESP_LOGE(TAG, "transfer submit failed");
            s_ready = false;
        } else {
            ESP_LOGD(TAG, "polling started, pktSize=%d", pktSize);
        }
    }
}

// ── Public API ─────────────────────────────────────────────────
void usbHidInit() {
    usb_host_config_t hcfg = {
        .skip_phy_setup = false,
        .intr_flags     = ESP_INTR_FLAG_LEVEL1,
    };
    usb_host_install(&hcfg);

    usb_host_client_config_t ccfg = {
        .is_synchronous    = true,
        .max_num_event_msg = 10,
        .async = {
            .client_event_callback = clientEventCb,
            .callback_arg          = nullptr,
        },
    };
    usb_host_client_register(&ccfg, &s_client);

    xTaskCreatePinnedToCore(usbTask, "usb_hid", 4096, nullptr, 5, nullptr, 0);
    ESP_LOGI(TAG, "USB Host initialized");
}

bool usbHidPoll(HidEvent& ev) {
    portENTER_CRITICAL(&s_mux);
    bool     hasConn = s_connEv;   s_connEv = false;
    bool     connVal = s_connVal;
    uint16_t vid     = s_vid;
    uint16_t pid     = s_pid;
    uint8_t  kro     = s_kro;
    bool     hasKey  = s_newKey;   s_newKey = false;
    uint8_t  kc      = s_kc;
    uint8_t  mod     = s_mod;
    bool     dn      = s_dn;
    bool     hasMod  = s_modEv;    s_modEv = false;
    portEXIT_CRITICAL(&s_mux);

    if (hasConn) {
        ev = { connVal ? HidEvent::Type::CONNECTED : HidEvent::Type::DISCONNECTED,
               0, 0, vid, pid, connVal ? kro : (uint8_t)0 };
        return true;
    }
    if (hasKey) {
        ev = { dn ? HidEvent::Type::KEY_DOWN : HidEvent::Type::KEY_UP, kc, mod, 0, 0, 0 };
        return true;
    }
    if (hasMod) {
        ev = { HidEvent::Type::MODIFIER, 0, mod, 0, 0, 0 };
        return true;
    }
    ev.type = HidEvent::Type::NONE;
    return false;
}

bool    usbHidConnected() { return s_connected; }
uint8_t usbHidKro()       { return s_kro; }

void usbHidSetFilter(uint16_t vid, uint16_t pid) {
    s_filterVid = vid;
    s_filterPid = pid;
    ESP_LOGI(TAG, "filter VID=%04X PID=%04X (0=any)", vid, pid);
}
