/**
 * fnc_client.cpp — WebSocket client for FluidNC
 *
 * Architecture:
 *  - Received WS TEXT frames are fed byte-by-byte into
 *    GrblParserC::collect(), followed by a '\n' terminator.
 *    GrblParserC parses the line and fires the callbacks.
 *  - fnc_send_line() (blocking) is NOT used.  Instead:
 *    fncClientSend() manages a circular buffer + s_ackPending flag.
 *  - show_ok() / show_error() / show_timeout() drain the buffer.
 *  - fnc_putchar() accumulates into s_txBuf and flushes on '\n'.
 *  - fnc_getchar() always returns -1 (push model).
 *  - FluidNC state (Idle/Run/Jog…) is exposed via fncClientState()
 *    and consumed by pad_controller to drive the LED.
 *    fnc_client does not depend on led_status.
 */

#include "fnc_client.h"
#include "config_store.h"
#include "web_portal.h"    // webPortalBroadcastFncLine
#include "GrblParserC.h"
#include <WebSocketsClient.h>
#include <esp_log.h>
#include <string.h>
#include <math.h>    // fabsf

static const char* TAG = "FNC";

// ── WebSocket instance ────────────────────────────────────────────
static WebSocketsClient s_ws;
static volatile bool    s_connected   = false;
static bool             s_initialized = false;

// ── Current FluidNC state (exposed via fncClientState()) ──────────
static FncState s_fncState = FncState::DISCONNECTED;

// Deferred reconfiguration (requested from HTTP callback, executed in loop)
static volatile bool    s_reconfigPending  = false;
static String           s_newHost;
static uint16_t         s_newPort = 0;

// Periodic '?' poll (like FluidDial)
// Interval read from configGet().fluidnc.pollInterval (0 = off)
static uint32_t s_lastPollAt = 0;

// ── GrblParserC : TX buffer (fnc_putchar → flush on '\n') ────────
static String s_txBuf;

// ── Circular command buffer ───────────────────────────────────────
static const int      QUEUE_SIZE     = 4;
static const uint32_t ACK_TIMEOUT_MS = 5000;  // no response in 5 s → purge

struct CmdEntry {
    // ONCE : pre-built cmd, count ignored
    // STEP : cmd empty, command built in drainQueue() with count×step
    String   cmd;
    uint8_t  count  = 1;

    // STEP only
    bool     isStep = false;
    char     axis   = 0;
    int8_t   dir    = 0;
    float    step   = 0.0f;
    uint32_t feed   = 0;
};

static CmdEntry  s_queue[QUEUE_SIZE];
static int       s_qHead      = 0;
static int       s_qCount     = 0;
static bool      s_ackPending = false;
static uint32_t  s_ackSentAt  = 0;   // send timestamp (for timeout)

// ── Jog command builder ───────────────────────────────────────────
// "$J=G91G21F{feed}{axis}{distance:.3f}"
static String buildJogCmd(char axis, float distance, uint32_t feed) {
    char buf[48];
    snprintf(buf, sizeof(buf), "$J=G91G21F%u%c%.3f", (unsigned)feed, axis, distance);
    return String(buf);
}

// ── Realtime detection ────────────────────────────────────────────
// Returns true if the byte is a FluidNC/Grbl realtime command.
// Source: realtime_cmd_t in GrblParserC.h
static bool isRealtime(uint8_t b) {
    return b == 0x18                          // Reset (Ctrl-X)
        || b == '?' || b == '~' || b == '!'  // StatusReport, CycleStart, FeedHold
        || (b >= 0x84 && b <= 0x8A)          // SafetyDoor, JogCancel, Debug, Macro0-3
        || (b >= 0x90 && b <= 0xA1);         // Feed/Rapid/Spindle overrides + Coolant
}

// ── Escape resolution \xNN → raw byte ────────────────────────────
// Allows storing "\x85" in the mapping for JogCancel, etc.
static String resolveEscape(const String& cmd) {
    if (cmd.length() == 4
            && cmd[0] == '\\' && cmd[1] == 'x'
            && isxdigit((unsigned char)cmd[2])
            && isxdigit((unsigned char)cmd[3])) {
        char buf[3] = { cmd[2], cmd[3], '\0' };
        uint8_t b = (uint8_t)strtol(buf, nullptr, 16);
        return String((char)b);
    }
    return cmd;
}

// ── Immediate send (assumes s_connected == true) ──────────────────
static void sendNow(const String& cmd) {
    String msg = cmd + "\n";
    bool ok = s_ws.sendTXT(msg);
    s_ackPending = true;
    s_ackSentAt  = millis();
    ESP_LOGI(TAG, "→ FNC [%s]: %s", ok ? "ok" : "FAIL", cmd.c_str());
}

// ── Realtime : BINARY frame, 1 byte, no ack ──────────────────────
void fncClientRealtime(uint8_t byte) {
    if (!s_connected) return;
    s_ws.sendBIN(&byte, 1);
    ESP_LOGI(TAG, "→ RT: 0x%02X", byte);
}

// ── Drain one queue entry if possible ────────────────────────────
static void drainQueue() {
    if (s_qCount == 0 || !s_connected) return;
    CmdEntry& e = s_queue[s_qHead];
    String cmd;
    if (e.isStep) {
        float dist = (float)e.dir * e.step * (float)e.count;
        cmd = buildJogCmd(e.axis, dist, e.feed);
        ESP_LOGI(TAG, "drain STEP %c%+.3f×%d → %s",
                 e.axis, (double)((float)e.dir * e.step), e.count, cmd.c_str());
    } else {
        cmd = e.cmd;
    }
    e.cmd    = "";
    e.count  = 1;
    e.isStep = false;
    s_qHead  = (s_qHead + 1) % QUEUE_SIZE;
    s_qCount--;
    sendNow(cmd);
}

// ── GrblParserC callbacks (C linkage = override weak defaults) ────
extern "C" {

void fnc_putchar(uint8_t ch) {
    // Realtime bytes → immediate BINARY frame, do not buffer
    if (isRealtime(ch)) {
        s_ws.sendBIN(&ch, 1);
        return;
    }
    if (ch == '\n') {
        if (!s_txBuf.isEmpty()) {
            s_ws.sendTXT(s_txBuf);
            ESP_LOGD(TAG, "putchar flush: %s", s_txBuf.c_str());
            s_txBuf = "";
        }
    } else {
        s_txBuf += (char)ch;
    }
}

int fnc_getchar() {
    return -1;   // push model: bytes arrive via collect()
}

int milliseconds() {
    return (int)millis();
}

// show_ok — "ok" received: ack satisfied, drain the queue
void show_ok() {
    ESP_LOGD(TAG, "← ok");
    s_ackPending = false;
    drainQueue();
}

// show_error — error:N received: same logic as ok
void show_error(int code) {
    ESP_LOGW(TAG, "← error:%d", code);
    s_ackPending = false;
    drainQueue();
}

// show_timeout — GrblParserC timeout (safety; push model should not trigger this)
void show_timeout() {
    ESP_LOGE(TAG, "FNC timeout — clearing ack");
    s_ackPending = false;
    drainQueue();
}

// show_state — map Grbl state string to FncState (LED is driven by pad_controller)
void show_state(const char* state) {
    ESP_LOGI(TAG, "state: %s", state);
    if      (strncmp(state, "Idle",  4) == 0) s_fncState = FncState::IDLE;
    else if (strncmp(state, "Run",   3) == 0) s_fncState = FncState::RUN;
    else if (strncmp(state, "Jog",   3) == 0) s_fncState = FncState::JOG;
    else if (strncmp(state, "Hold",  4) == 0) s_fncState = FncState::HOLD;
    else if (strncmp(state, "Door",  4) == 0) s_fncState = FncState::HOLD;
    else if (strncmp(state, "Home",  4) == 0) s_fncState = FncState::HOME;
    else if (strncmp(state, "Alarm", 5) == 0) s_fncState = FncState::ALARM;
    // Check / Sleep → keep current state
}

// show_alarm — "ALARM:N" line distinct from status reports
void show_alarm(int alarm) {
    ESP_LOGW(TAG, "ALARM %d", alarm);
    s_fncState = FncState::ALARM;
}

}  // extern "C"

// ── WebSocket event ───────────────────────────────────────────────
static void wsEvent(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {

        case WStype_CONNECTED:
            s_connected  = true;
            s_ackPending = false;
            s_qCount     = 0;
            s_qHead      = 0;
            s_lastPollAt = millis();
            s_fncState   = FncState::IDLE;   // optimistic — corrected by show_state()
            ESP_LOGI(TAG, "FluidNC connected ✓");
            break;

        case WStype_DISCONNECTED:
            s_connected  = false;
            s_ackPending = false;
            s_qCount     = 0;
            s_qHead      = 0;
            s_fncState   = FncState::DISCONNECTED;
            ESP_LOGW(TAG, "FluidNC disconnected (retry in 5s)");
            break;

        // ── FluidDial: handle TEXT and BIN identically ───────────
        // FluidNC responses (ok / error:N / status reports) may
        // arrive in either frame type depending on the version.
        case WStype_TEXT:
        case WStype_BIN: {
            // ESP3D application PING → silent PONG
            if (length == 4 && memcmp(payload, "PING", 4) == 0) {
                s_ws.sendTXT("PONG");
                ESP_LOGD(TAG, "→ PONG (ESP3D keepalive)");
                break;
            }

            ESP_LOGI(TAG, "← FNC [%s]: %.*s",
                     type == WStype_BIN ? "BIN" : "TXT",
                     (int)length, (char*)payload);

            // Forward raw line to the portal (FluidNC tab)
            String line((char*)payload, length);
            while (!line.isEmpty() &&
                   (line.charAt(line.length() - 1) == '\n' ||
                    line.charAt(line.length() - 1) == '\r')) {
                line.remove(line.length() - 1);
            }
            if (!line.isEmpty()) webPortalBroadcastFncLine(line);

            // Feed into GrblParserC (strip \r, keep \n)
            for (size_t i = 0; i < length; i++) {
                if (payload[i] != '\r') collect(payload[i]);
            }
            if (length == 0 || payload[length - 1] != '\n') collect('\n');
            break;
        }

        case WStype_ERROR:
            ESP_LOGE(TAG, "WS error");
            break;

        case WStype_PING:
        case WStype_PONG:
            ESP_LOGD(TAG, "WS PING/PONG");
            break;

        default:
            break;
    }
}

// ── Helpers ───────────────────────────────────────────────────────
static void startWs(const String& host, uint16_t port) {
    s_ws.begin(host.c_str(), port, "/", "arduino");   // subprotocol required by FluidNC
    s_ws.onEvent(wsEvent);
    s_ws.setReconnectInterval(5000);
    s_ws.enableHeartbeat(5000, 2000, 1);
    s_initialized = true;
    ESP_LOGI(TAG, "FNC → ws://%s:%d/ [arduino]", host.c_str(), port);
}

// ── Public API ────────────────────────────────────────────────────
void fncClientInit() {
    const AppConfig& cfg = configGet();
    if (cfg.fluidnc.host.isEmpty()) {
        ESP_LOGW(TAG, "no FluidNC host configured — client inactive");
        return;
    }
    startWs(cfg.fluidnc.host, cfg.fluidnc.port);
}

void fncClientUpdate() {
    // Deferred reconfiguration
    if (s_reconfigPending) {
        s_reconfigPending = false;
        if (s_initialized) {
            s_ws.disconnect();
            s_connected   = false;
            s_initialized = false;
        }
        if (!s_newHost.isEmpty()) {
            startWs(s_newHost, s_newPort);
        }
    }

    // Retry if not yet initialized but a host is configured
    if (!s_initialized) {
        static uint32_t s_retryAt = 0;
        uint32_t now = millis();
        if (now - s_retryAt >= 30000UL) {
            s_retryAt = now;
            const AppConfig& cfg = configGet();
            if (!cfg.fluidnc.host.isEmpty()) {
                startWs(cfg.fluidnc.host, cfg.fluidnc.port);
            }
        }
    }

    if (s_initialized) s_ws.loop();

    // Periodic '?' poll (BINARY realtime frame) — like FluidDial
    if (s_connected) {
        uint16_t interval = configGet().fluidnc.pollInterval;
        if (interval > 0) {
            uint32_t now = millis();
            if (now - s_lastPollAt >= interval) {
                s_lastPollAt = now;
                uint8_t qmark = '?';
                s_ws.sendBIN(&qmark, 1);
                ESP_LOGD(TAG, "→ ? (poll)");
            }
        }
    }

    // Ack timeout: no response in ACK_TIMEOUT_MS → purge
    if (s_ackPending && (millis() - s_ackSentAt >= ACK_TIMEOUT_MS)) {
        ESP_LOGW(TAG, "ack timeout — clearing pending, draining queue (%d)", s_qCount);
        s_ackPending = false;
        drainQueue();
    }
}

bool     fncClientConnected() { return s_connected; }
FncState fncClientState()     { return s_fncState;  }

void fncClientSend(const String& cmd) {
    if (!s_connected) {
        ESP_LOGW(TAG, "FNC not connected — drop: %s", cmd.c_str());
        return;
    }

    String resolved = resolveEscape(cmd);

    // Realtime: known single byte → BINARY, no queue, no ack
    if (resolved.length() == 1 && isRealtime((uint8_t)resolved[0])) {
        fncClientRealtime((uint8_t)resolved[0]);
        return;
    }

    if (!s_ackPending) {
        sendNow(resolved);
        return;
    }

    // Coalescing: same command as last queue entry?
    if (s_qCount > 0) {
        int tailIdx = (s_qHead + s_qCount - 1) % QUEUE_SIZE;
        CmdEntry& tail = s_queue[tailIdx];
        if (tail.cmd == resolved && tail.count < 255) {
            tail.count++;
            ESP_LOGI(TAG, "coalesced: %s (x%d)", resolved.c_str(), tail.count);
            return;
        }
    }

    if (s_qCount >= QUEUE_SIZE) {
        ESP_LOGW(TAG, "cmd queue full — drop: %s", resolved.c_str());
        return;
    }

    int slot = (s_qHead + s_qCount) % QUEUE_SIZE;
    s_queue[slot].cmd   = resolved;
    s_queue[slot].count = 1;
    s_qCount++;
    ESP_LOGI(TAG, "queued: %s (%d in queue)", resolved.c_str(), s_qCount);
}

void fncClientJogStep(char axis, int8_t dir, float step, uint32_t feed) {
    if (!s_connected) { ESP_LOGW(TAG, "jog step — not connected"); return; }

    if (!s_ackPending) {
        sendNow(buildJogCmd(axis, (float)dir * step, feed));
        return;
    }

    // Coalescing: same axis, direction, step and feed at queue tail?
    if (s_qCount > 0) {
        int tailIdx = (s_qHead + s_qCount - 1) % QUEUE_SIZE;
        CmdEntry& tail = s_queue[tailIdx];
        if (tail.isStep && tail.axis == axis && tail.dir == dir
                && fabsf(tail.step - step) < 0.0001f && tail.feed == feed
                && tail.count < 255) {
            tail.count++;
            ESP_LOGI(TAG, "jog step coalesced: %c%+.3f ×%d",
                     axis, (double)((float)dir * step), tail.count);
            return;
        }
    }

    if (s_qCount >= QUEUE_SIZE) { ESP_LOGW(TAG, "jog step queue full — drop"); return; }

    int slot = (s_qHead + s_qCount) % QUEUE_SIZE;
    s_queue[slot] = CmdEntry{};
    s_queue[slot].isStep = true;
    s_queue[slot].axis   = axis;
    s_queue[slot].dir    = dir;
    s_queue[slot].step   = step;
    s_queue[slot].feed   = feed;
    s_qCount++;
    ESP_LOGI(TAG, "jog step queued: %c%+.3f (%d in queue)",
             axis, (double)((float)dir * step), s_qCount);
}

bool fncClientJogCont(char axis, int8_t dir, uint32_t feed) {
    if (!s_connected) { ESP_LOGW(TAG, "jog cont — not connected"); return false; }
    if (s_ackPending) { ESP_LOGW(TAG, "jog cont ignored — ack pending"); return false; }
    sendNow(buildJogCmd(axis, (float)dir * 100000.0f, feed));
    ESP_LOGI(TAG, "jog cont: %c%+d", axis, dir);
    return true;
}

void fncClientRequestReconfigure(const String& host, uint16_t port) {
    s_newHost         = host;
    s_newPort         = port;
    s_reconfigPending = true;
    ESP_LOGI(TAG, "deferred reconfig → %s:%d", host.c_str(), port);
}
