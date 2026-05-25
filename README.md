# FluidNCPad

**Turn any HID device into a pendant for FluidNC.**

![FluidNCPad](FluidNCPad.png)

FluidNCPad is an ESP32-S3 firmware that bridges any USB HID device — numpad, macro pad, keyboard, joystick, or wireless RF dongle — to a [FluidNC](https://github.com/bdring/FluidNC) CNC controller over WebSocket.
No PC required. Every key is fully configurable through a built-in web portal.

---

## Features

- **Universal HID input** — wired USB or wireless via nRF24L01+ dongle (appears as standard USB HID — transparent to the firmware)
- **Three action modes** per key
  - `once` — any GCode or FluidNC command (`$H`, `$X`, realtime bytes auto-routed as binary)
  - `step` — incremental jog with multiplicative coalescing (rapid presses accumulate distance)
  - `cont` — continuous jog on key-down, automatic JogCancel on key-up
- **Full FluidNC pendant** — Jog X/Y/Z/A, Feed & Spindle overrides, Homing, Reset, Macros
- **Web portal** — configure from any browser, no USB cable needed
  - Key mapping editor with suggestion presets
  - WiFi STA + AP concurrent — portal always at `192.168.4.1`
  - mDNS: `http://fluidncpad.local`
  - FluidNC reconnects on host/port change without reboot
- **WS2812 LED** — visual machine state (Idle / Run / Jog / Hold / Alarm / …)
- **VID/PID filter** — restrict to a specific device if needed

---

## Hardware

| Component | Details |
|-----------|---------|
| MCU | YD-ESP32-S3 (ESP32-S3-N16R8 — 16 MB Flash, 8 MB PSRAM) |
| Input | USB-A Host — wired HID device or nRF24L01+ dongle |
| Power | USB-C 5V / 1A minimum |
| LED | WS2812 on GPIO 48 (configurable, -1 to disable) |
| FluidNC | Any FluidNC v3/v4 reachable over WiFi |

Any standard USB HID keyboard, numpad, macro pad or joystick is supported.
Wireless nRF24L01+ keypads work out of the box via their USB dongle.

---

## How It Works

```
┌──────────────────┐  USB (wired)   ┌─────────────────┐   WebSocket   ┌─────────┐
│  Any HID Device  │ ─────────────▶ │                 │ ────────────▶ │ FluidNC │
│  or RF Dongle    │                │   ESP32-S3      │               └─────────┘
└──────────────────┘                │                 │
                                    │  pad_controller │
        WiFi                        │  key_mapping    │
  ┌─────────────┐                   │  fnc_client     │
  │   Browser   │ ◀──────────────── │  web_portal     │
  │ (any device)│    HTTP / WS      └─────────────────┘
  └─────────────┘
```

**Core modules:**

| Module | Responsibility |
|--------|---------------|
| `usb_hid` | USB Host driver, HID report parsing, key event queue |
| `pad_controller` | HID event dispatch → FNC actions, LED state, WS broadcast |
| `key_mapping` | Resolve keycode + modifier → `KeyAction` (once / step / cont) |
| `fnc_client` | FluidNC WebSocket client, command queue, GrblParserC |
| `web_portal` | AsyncWebServer HTTP + WebSocket, static file serving |
| `config_store` | JSON persistence on LittleFS (`/config.json`) |
| `led_status` | WS2812 state machine |
| `wifi_manager` | AP + STA concurrent, mDNS, deferred reconnect |

---

## Getting Started

### Prerequisites

- [PlatformIO](https://platformio.org/) (CLI or VS Code extension)
- ESP32-S3 board with USB Host support (YD-ESP32-S3 recommended)

### Build & Flash

```bash
# Clone
git clone https://github.com/yourname/FluidNCPad.git
cd FluidNCPad

# Flash firmware + filesystem (first time)
./flash.sh

# Firmware only
./flash.sh --fw

# Filesystem only (web portal update)
./flash.sh --fs

# Custom port
./flash.sh --port /dev/ttyUSB1
```

Or with PlatformIO directly:

```bash
pio run -t upload        # firmware
pio run -t uploadfs      # filesystem (web portal)
```

### First Boot

1. Power the ESP32-S3
2. Connect to WiFi AP **`FluidNCPad`** (open by default)
3. Open `http://192.168.4.1`
4. **WiFi** tab → enter your network credentials → **Save**
5. **FluidNC** tab → enter FluidNC host / port → **Save**
6. Plug your HID device into the USB-A port

---

## Configuration

All settings are persisted in `/config.json` on LittleFS and survive reboots and firmware updates.

### Tabs

**ESP32** — LED pin, brightness, hostname

**WiFi** — STA credentials, AP SSID / password

**FluidNC** — host, port, status poll interval (ms — `0` = off)

**Keyboard** — VID/PID device filter, key mapping

### Key Mapping

Each key can be mapped to one of three modes:

| Mode | Description | Fields |
|------|-------------|--------|
| `once` | Send a single command | `cmd` — any GCode, `$H`, `!`, `\x85`… |
| `step` | Incremental jog | `axis`, `dir`, `step` (mm), `feed` (mm/min) |
| `cont` | Continuous jog | `axis`, `dir`, `feed` (mm/min) |

**Realtime commands** in `once` mode (`!`, `~`, `\x18`, `\x85`, overrides…) are automatically
routed as single-byte binary WebSocket frames — bypassing the command queue, no ack wait.

**Suggestion presets** are available in edit mode via the combo picker.
The preset list is loaded from `/suggestions.json` on LittleFS — edit it to add your own.

### Edit Mode

Click **✏ Edit** in the Keyboard tab:
- FNC commands are blocked during editing (safe to reconfigure live)
- Press a physical key → row highlighted or created automatically
- Pick a suggestion preset → fields pre-filled
- Click **✓ Done** → **Save**

---

## LED States

| Color | Pattern | State |
|-------|---------|-------|
| White | Solid | Boot |
| Blue | Slow blink 500 ms | Waiting for HID device |
| Cyan | Slow blink 500 ms | HID ready, FluidNC unreachable |
| Green | Solid | FluidNC Idle — ready |
| Blue | Solid | FluidNC Run — job in progress |
| Blue | Fast pulse 150 ms | FluidNC Jog |
| Orange | Blink 600 ms | Feed Hold / Safety Door |
| White | Blink 250 ms | Homing |
| Red | Fast blink 200 ms | Alarm |
| Yellow | Flash 100 ms | Key press (returns to previous state) |
| Red | 3× blink + 1 s pause | Config error (LittleFS) |

---

## Project Structure

```
FluidNCPad/
├── src/
│   ├── common_types.h      # Shared domain types (CmdMode, FncState, KeyAction)
│   ├── main.cpp            # Boot sequence + minimal loop()
│   ├── pad_controller.cpp  # HID orchestrator (dispatch, LED, WS broadcast)
│   ├── fnc_client.cpp      # FluidNC WebSocket client + GrblParserC
│   ├── key_mapping.cpp     # Keycode → KeyAction resolution
│   ├── usb_hid.cpp         # USB Host driver (ESP-IDF native)
│   ├── web_portal.cpp      # HTTP server + WebSocket portal
│   ├── config_store.cpp    # JSON config persistence (LittleFS)
│   ├── led_status.cpp      # WS2812 state machine
│   ├── wifi_manager.cpp    # AP + STA concurrent + mDNS
│   └── GrblParserC.{h,c}  # Grbl/FluidNC response parser (Mitch Bradley)
├── data/
│   ├── index.html          # Web portal UI
│   ├── app.js
│   ├── style.css
│   └── suggestions.json    # Preset commands for the mapping editor
├── flash.sh                # Build + flash helper
└── platformio.ini
```

---

## Contributing

Issues and PRs are welcome.

A few invariants to respect:
- `GrblParserC.{h,c}` is an external library — do not modify it
- Realtime commands must never go through the command queue (`fncClientRealtime()` bypasses it by design)
- The web portal must remain accessible during jog

---

## License

[MIT](LICENSE) — © 2025 Créalia

---

## Acknowledgements

- [GrblParserC](https://github.com/MitchBradley/GrblParserC) — Mitch Bradley
- [FluidNC](https://github.com/bdring/FluidNC) — Bart Dring
- [FluidDial](https://github.com/bdring/FluidDial) — reference WebSocket implementation
- [ESPAsyncWebServer](https://github.com/mathieucarbou/ESPAsyncWebServer)
- [ArduinoJson](https://arduinojson.org/)
