/**
 * POC: HID Numpad → T-Display-S3 Touch
 *
 * USB HOST via ESP-IDF usb_host (même pattern que ESP32_Host_MIDI du corpus)
 * LovyanGFX 8-bit parallèle pour l'affichage
 *
 * Pins T-Display-S3 Touch:
 *   POWER_ON=15  LCD: D0-D7=39-48  WR=8 RD=9 CS=6 DC=7 RST=5 BL=38
 *   Touch: SDA=18 SCL=17 INT=16 RST=21
 */

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <Arduino.h>
#include <usb/usb_host.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// ── Display config T-Display-S3 Touch (8-bit parallel) ────────
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789   _panel;
  lgfx::Bus_Parallel8  _bus;
  lgfx::Light_PWM      _light;
  lgfx::Touch_CST816S  _touch;
public:
  LGFX() {
    { auto c = _bus.config();
      c.freq_write = 20000000;
      c.pin_wr=8; c.pin_rd=9; c.pin_rs=7;
      c.pin_d0=39; c.pin_d1=40; c.pin_d2=41; c.pin_d3=42;
      c.pin_d4=45; c.pin_d5=46; c.pin_d6=47; c.pin_d7=48;
      _bus.config(c); _panel.setBus(&_bus); }
    { auto c = _panel.config();
      c.pin_cs=6; c.pin_rst=5;
      c.panel_width=170; c.panel_height=320;
      c.memory_width=170; c.memory_height=320;
      c.invert=true; c.rgb_order=false;
      _panel.config(c); }
    { auto c = _light.config();
      c.pin_bl=38; c.pwm_channel=7;
      _light.config(c); _panel.setLight(&_light); }
    { auto c = _touch.config();
      c.pin_int=16; c.pin_rst=21;
      c.i2c_port=0; c.i2c_addr=0x15;
      c.pin_sda=18; c.pin_scl=17; c.freq=400000;
      c.x_min=0; c.x_max=169; c.y_min=0; c.y_max=319;
      _touch.config(c); _panel.setTouch(&_touch); }
    setPanel(&_panel);
  }
};

static LGFX        lcd;
static LGFX_Sprite canvas(&lcd);

// ── USB HID HOST (ESP-IDF usb_host) ───────────────────────────
static usb_host_client_handle_t s_client    = nullptr;
static usb_device_handle_t      s_device    = nullptr;
static usb_transfer_t*          s_xfer      = nullptr;
static TaskHandle_t             s_usbTask   = nullptr;
static volatile bool            s_usbReady  = false;
static volatile bool            s_connected = false;
static uint8_t                  s_hidIface  = 0;

// Clé partagée USB task ↔ main (portMUX pour dual-core safety)
static portMUX_TYPE  s_mux       = portMUX_INITIALIZER_UNLOCKED;
static volatile uint8_t s_kc     = 0;
static volatile bool    s_dn     = false;
static volatile bool    s_new    = false;
static volatile bool    s_numlock = true;   // NumLock ON par défaut
static volatile bool    s_ledUpdate = false;

// Forward declarations
static void onReceive(usb_transfer_t* xfer);
static void processConfig(const usb_config_desc_t* cfg);
static void clientEventCb(const usb_host_client_event_msg_t* msg, void*);

// ── HID SET_REPORT : commande les LEDs du clavier ─────────────
static void onCtrlDone(usb_transfer_t* t) { usb_host_transfer_free(t); }

static void sendLEDs(uint8_t leds) {
    if (!s_usbReady) return;
    usb_transfer_t* ctrl;
    if (usb_host_transfer_alloc(8 + 1, 0, &ctrl) != ESP_OK) return;
    ctrl->device_handle    = s_device;
    ctrl->bEndpointAddress = 0;          // endpoint 0 = control
    ctrl->callback         = onCtrlDone;
    ctrl->context          = nullptr;
    ctrl->num_bytes        = 8 + 1;
    // Setup packet (USB spec 9.3)
    ctrl->data_buffer[0] = 0x21;         // bmRequestType: Host→Device, Class, Interface
    ctrl->data_buffer[1] = 0x09;         // bRequest: SET_REPORT
    ctrl->data_buffer[2] = 0x00;         // wValue lo: Report ID = 0
    ctrl->data_buffer[3] = 0x02;         // wValue hi: Report Type = Output
    ctrl->data_buffer[4] = s_hidIface;   // wIndex: interface number
    ctrl->data_buffer[5] = 0x00;
    ctrl->data_buffer[6] = 0x01;         // wLength: 1 byte
    ctrl->data_buffer[7] = 0x00;
    ctrl->data_buffer[8] = leds;         // bit0=NumLock bit1=CapsLock bit2=Scroll
    usb_host_transfer_submit_control(s_client, ctrl);
}

// ── USB task : tourne sur core 0 ───────────────────────────────
static void usbHostTask(void*) {
    uint32_t flags = 0;
    for (;;) {
        usb_host_lib_handle_events(1, &flags);
        usb_host_client_handle_events(s_client, 1);
    }
}

// ── Callback réception HID report ─────────────────────────────
static void onReceive(usb_transfer_t* xfer) {
    if (xfer->status == 0 && xfer->actual_num_bytes >= 3) {
        uint8_t* d = xfer->data_buffer;
        // Boot protocol : [modifier, reserved, kc0..kc5]
        uint8_t kc = d[2];
        portENTER_CRITICAL(&s_mux);
        if (kc != s_kc || (kc == 0) != !s_dn) {
            // Toggle NumLock sur front descendant (relâché)
            if (s_kc == 0x53 && kc == 0) {
                s_numlock  = !s_numlock;
                s_ledUpdate = true;
            }
            s_kc  = kc;
            s_dn  = (kc != 0);
            s_new = true;
        }
        portEXIT_CRITICAL(&s_mux);
    }
    if (s_usbReady) usb_host_transfer_submit(xfer);
}

// ── Callback connexion/déconnexion device ─────────────────────
static void clientEventCb(const usb_host_client_event_msg_t* msg, void*) {
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        usb_host_device_open(s_client, msg->new_dev.address, &s_device);
        const usb_config_desc_t* cfg;
        if (usb_host_get_active_config_descriptor(s_device, &cfg) == ESP_OK)
            processConfig(cfg);
        s_connected  = true;
        s_ledUpdate  = true;   // envoyer état NumLock initial
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        s_usbReady  = false;
        s_connected = false;
        if (s_xfer) { usb_host_transfer_free(s_xfer); s_xfer = nullptr; }
        usb_host_device_close(s_client, s_device);
        portENTER_CRITICAL(&s_mux);
        s_kc=0; s_dn=false; s_new=true;
        portEXIT_CRITICAL(&s_mux);
    }
}

// ── Parcourt le config descriptor, cherche HID + endpoint IN ──
static void processConfig(const usb_config_desc_t* cfg) {
    const uint8_t* p   = cfg->val;
    uint16_t       tot = cfg->wTotalLength;
    uint16_t       i   = 0;

    while (i < tot) {
        uint8_t len  = p[i];
        if (len < 2 || i + len > tot) break;
        uint8_t type = p[i + 1];

        if (type == 0x04 && len >= 9) {           // Interface descriptor
            uint8_t ifNum   = p[i + 2];
            uint8_t altSet  = p[i + 3];
            uint8_t ifClass = p[i + 5];

            if (ifClass == 0x03) {                 // HID
                s_hidIface = ifNum;
                usb_host_interface_claim(s_client, s_device, ifNum, altSet);
                uint16_t j = i + len;
                while (j < tot) {
                    uint8_t elen  = p[j];
                    if (elen < 2 || j + elen > tot) break;
                    uint8_t etype = p[j + 1];
                    if (etype == 0x04) break;      // prochaine interface
                    if (etype == 0x05 && elen >= 7) {
                        uint8_t  epAddr = p[j + 2];
                        uint8_t  epAttr = p[j + 3];
                        uint16_t maxPkt = p[j + 4] | (p[j + 5] << 8);
                        if ((epAddr & 0x80) && (epAttr & 0x03) == 0x03) { // IN + interrupt
                            if (maxPkt == 0) maxPkt = 8;
                            if (maxPkt > 64) maxPkt = 64;
                            if (usb_host_transfer_alloc(maxPkt, 0, &s_xfer) == ESP_OK && s_xfer) {
                                s_xfer->device_handle    = s_device;
                                s_xfer->bEndpointAddress = epAddr;
                                s_xfer->callback         = onReceive;
                                s_xfer->context          = nullptr;
                                s_xfer->num_bytes        = maxPkt;
                                s_usbReady = true;
                                usb_host_transfer_submit(s_xfer);
                            }
                            return;
                        }
                    }
                    j += elen;
                }
            }
        }
        i += len;
    }
}

// ── Init USB HOST ──────────────────────────────────────────────
static void usbHostInit() {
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

    xTaskCreatePinnedToCore(usbHostTask, "usb_hid", 4096, nullptr, 5, &s_usbTask, 0);
}

// ── Keycode → label ────────────────────────────────────────────
static const char* keyLabel(uint8_t kc) {
    switch (kc) {
        case 0x53: return "NumLock";
        case 0x54: return "KP /";
        case 0x55: return "KP *";
        case 0x56: return "KP -";
        case 0x57: return "KP +";
        case 0x58: return "ENTER";
        case 0x59: return "1";  case 0x5A: return "2";  case 0x5B: return "3";
        case 0x5C: return "4";  case 0x5D: return "5";  case 0x5E: return "6";
        case 0x5F: return "7";  case 0x60: return "8";  case 0x61: return "9";
        case 0x62: return "0";  case 0x63: return ".";
        default: { static char b[8]; snprintf(b,8,"[%02X]",kc); return b; }
    }
}

// ── État affichage ─────────────────────────────────────────────
#define LOG_MAX 10
static String keyLog[LOG_MAX];
static int    logHead = 0;
static bool   dirty   = true;

static void render(bool connected, bool keyDown, uint8_t kc) {
    canvas.fillScreen(TFT_BLACK);

    // Header
    canvas.setTextSize(1);
    canvas.setTextColor(0x07FF, TFT_BLACK);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString("HID Pendant POC", 8, 6);
    canvas.setTextDatum(TR_DATUM);
    canvas.setTextColor(connected ? TFT_GREEN : TFT_RED, TFT_BLACK);
    canvas.drawString(connected ? "USB OK" : "No USB", 316, 6);
    canvas.drawLine(0, 22, 320, 22, 0x4208);

    // Touche courante
    canvas.setTextDatum(MC_DATUM);
    if (keyDown && kc) {
        canvas.setTextColor(TFT_YELLOW, TFT_BLACK);
        canvas.setTextSize(5);
        canvas.drawString(keyLabel(kc), 160, 70);
    } else if (!connected) {
        canvas.setTextColor(0x4208, TFT_BLACK);
        canvas.setTextSize(2);
        canvas.drawString("Brancher numpad", 160, 70);
    } else {
        canvas.setTextColor(0x4208, TFT_BLACK);
        canvas.setTextSize(4);
        canvas.drawString("---", 160, 70);
    }

    canvas.drawLine(0, 118, 320, 118, 0x4208);

    // Historique
    canvas.setTextDatum(TL_DATUM);
    canvas.setTextSize(1);
    int cnt = min(logHead, LOG_MAX);
    for (int i = 0; i < cnt; i++) {
        int idx = (logHead - cnt + i) % LOG_MAX;
        canvas.setTextColor(i == cnt-1 ? TFT_WHITE : 0x6B4D, TFT_BLACK);
        canvas.drawString(keyLog[idx].c_str(), 6 + i * 31, 130);
    }
    canvas.setTextColor(0x4208, TFT_BLACK);
    canvas.setTextDatum(BL_DATUM);
    canvas.drawString("historique ->", 6, 168);

    canvas.pushSprite(0, 0);
}

// ── Setup / Loop ───────────────────────────────────────────────
void setup() {
    Serial.begin(115200);

    pinMode(15, OUTPUT); digitalWrite(15, HIGH);  // POWER_ON LCD
    pinMode(21, OUTPUT); digitalWrite(21, LOW);   // Touch reset
    delay(200);
    digitalWrite(21, HIGH);
    delay(200);

    lcd.init();
    lcd.setRotation(1);
    lcd.setBrightness(220);
    canvas.createSprite(lcd.width(), lcd.height());

    render(false, false, 0);

    usbHostInit();
}

void loop() {
    uint8_t kc; bool dn, newKey, ledUpd, nl;
    portENTER_CRITICAL(&s_mux);
    kc = s_kc; dn = s_dn; newKey = s_new; s_new = false;
    ledUpd = s_ledUpdate; s_ledUpdate = false;
    nl = s_numlock;
    portEXIT_CRITICAL(&s_mux);

    if (ledUpd) sendLEDs(nl ? 0x01 : 0x00);   // bit0 = NumLock

    if (newKey || dirty) {
        dirty = false;
        if (dn && kc) {
            keyLog[logHead % LOG_MAX] = keyLabel(kc);
            logHead++;
        }
        render(s_connected, dn, kc);
    }
}
