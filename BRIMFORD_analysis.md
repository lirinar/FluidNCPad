# BRIMFORD Keyboard — Analyse firmware & protocole

## Hardware

- **Modèle** : BRIMFORD one-hand keyboard (Amazon FR B0CYLNY9JJ)
- **Chip** : WCH **CH57x** (même famille que CH340 — Qinheng Microelectronics)
- **Specs** : 12 touches + 2 encodeurs rotatifs, 3 layers programmables
- **Connectivité** : 2.4GHz + BT + USB-C, batterie 1000mAh

## Identification USB (dongle 2.4GHz)

| Paramètre | Valeur |
|-----------|--------|
| VID | `0x1189` (Trisat Industrial — alias WCH CH57x) |
| PID principal | `0x8840` ou `0x8842` |
| Autres PIDs connus | `0x8830`, `0x8831`, `0x8832`, `0x8833`, `0x8850`, `0x8851`, `0x8890` |
| VID alternatif | `0x514c` (certaines variantes) |

> Le chip est le même que sur des dizaines de macro-pads chinois vendus sous des dizaines de marques différentes.

## Protocole HID

### Réception des frappes (ce qu'on utilise)

**Standard HID keyboard boot protocol** — exactement comme un clavier USB classique :
- Report 8 bytes : `[modifier, reserved, kc0, kc1, kc2, kc3, kc4, kc5]`
- Keycodes USB HID standard (0x04–0x73, etc.)
- Le firmware ESP32 POC lit déjà ce format sans modification

### Configuration des layers (optionnel / Windows)

- **Taille rapport** : 65 bytes (1 byte Report ID `0x00` + 64 bytes data)
- **Structure** : 3 layers × 60 slots de touches = 180 bytes total
- **Magic header** : `0xFEFD` dans le buffer de commande
- **Modificateurs supportés** : Ctrl, Shift, Alt, Win, Right variants
- **Commandes principales** : `SendLayer(index)`, `Read_Configuration`, `KB_UpData_SoftWare`

## Outil open-source déjà reversé

**[kriomant/ch57x-keyboard-tool](https://github.com/kriomant/ch57x-keyboard-tool)** (Rust)

- Supporte `1189:8840`, `1189:8842`, `1189:8890`
- Protocole complet documenté + implémenté
- Configuration via YAML, 3 layers, touches + modificateurs
- Disponible sur [crates.io](https://crates.io/crates/ch57x-keyboard-tool)

```yaml
# Exemple de config YAML (format ch57x-keyboard-tool)
# Permet de reprogrammer les layers depuis Linux sans Windows
layers:
  - keys: [KC_1, KC_2, KC_3, ...]   # Layer 1
  - keys: [...]                       # Layer 2
  - keys: [...]                       # Layer 3
```

## Soft Windows fourni (KEY_PRO)

| Élément | Détail |
|---------|--------|
| Techno | Qt5.14.2 + hidapi.dll, MinGW 32-bit |
| Sources | Absentes (uniquement .o compilés + MOC générés) |
| Chemin original | `C:\Users\Administrator\Desktop\QTduoyan\KEY_PRO\` |
| Classes principales | `Widget` (UI), `Dialog1` (sélection modèle), `Dialog2` (assignation touche), `MyThread` (USB) |
| Modèles supportés | `KB_12key_2VT`, `BT_12key_2VT`, `KB_9key_3VT`, `KB_6key_2VT`... |

## Implications pour FluidProxy

### Réception (firmware ESP32)
Le dongle 2.4GHz reporte des keycodes HID standard → **firmware POC fonctionne sans modification**. À la connexion du dongle, `processConfig()` détectera une interface HID class `0x03` + endpoint interrupt IN, exactement comme le numpad filaire.

### Reprogrammation depuis ESP32 (optionnel)
Si on veut configurer les layers depuis l'ESP32 (ex: forcer un mapping par défaut FluidNC au premier boot) :
- Protocole documenté dans `ch57x-keyboard-tool`
- 65-byte HID write via `usb_host_transfer_submit_control()`
- Non nécessaire pour le MVP — le clavier est pré-configuré via Windows

### Vérification à la livraison
1. Brancher dongle sur GPIO19/20 + 5V
2. Flasher firmware POC existant
3. Vérifier logs UART : VID/PID attendu `1189:8840` ou `1189:8842`
4. Les touches doivent apparaître dans l'historique écran

---

## Prochaines étapes (après validation dongle)

1. **WiFi WebSocket → FluidNC** (port 81)
2. **Mapping keycode → commande** (JSON sur LittleFS)
3. **DRO live** (X/Y/Z depuis status FluidNC)
4. **UI écran** adaptée au pendant
5. **Page web config** (ESPAsyncWebServer)
