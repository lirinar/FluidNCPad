# FluidNCPad — Instructions de développement

## Contexte projet

FluidNCPad est un firmware ESP32-S3 (YD-ESP32-S3) qui fait le pont entre un pavé numérique USB HID (BRIMFORD) et un contrôleur CNC FluidNC via WebSocket.

```
[Pavé USB HID] → [ESP32-S3] → [FluidNC via WebSocket ws://host/]
                     ↕
              [Portail web de config]
```

---

## Chantier en cours : intégration protocole FluidNC

### Contexte

Le `fnc_client` actuel est basique (send/receive brut). Il faut implémenter le protocole FluidNC correctement : parsing des réponses, gestion des modes jog, real-time commands.

### Ressources disponibles dans le repo

- **`corpus/GrblParser/src/GrblParserC.{h,c}`** — parser officiel de Mitch Bradley (auteur FluidNC). À intégrer tel quel, pas à réécrire.
- **`../Firmeware/FluidDial-main/src/`** — pendant officiel FluidNC (référence d'implémentation). Voir notamment `FluidNCModel.cpp`, `MultiJogScene.cpp`.

---

## Protocole FluidNC — Rappel

### 3 catégories de commandes

**1. Commandes standard** (ligne + `\n`)
- FluidNC répond `ok` ou `error:N`
- Une seule en vol à la fois (mécanisme `_ackwait` de GrblParserC)
- Exemples : `$H`, `$X`, `$G`, `G0 X0 Y0`, `$RI=200`

**2. Real-time** (octet unique, sans `\n`, prioritaire)
- Traité immédiatement même pendant un job
- Envoyé dans une frame WebSocket séparée, sans `\n`

| Octet | Nom | Effet |
|-------|-----|-------|
| `0x18` | Reset | Soft reset |
| `0x3F` (`?`) | StatusReport | Demande état immédiat |
| `0x7E` (`~`) | CycleStart | Reprendre |
| `0x21` (`!`) | FeedHold | Pause |
| `0x85` | JogCancel | Annuler jog en cours |
| `0x90`…`0x9D` | Feed/Spindle Ovr | Overrides |
| `0xA0`, `0xA1` | Coolant | Toggle flood/mist |

**3. Jog** (`$J=G91G21X1F500\n`)
- Traité comme commande standard mais avec queue dédiée dans FluidNC
- `_ackwait` de GrblParserC suffit pour limiter à 1 jog en vol (Option B retenue)
- Les commandes en attente sont gérées par le buffer circulaire côté FluidNCPad (voir ci-dessous)

---

## Buffer circulaire de commandes

### Problème

`fncClientSend()` droppait silencieusement toute commande arrivant pendant qu'un `ok` est attendu (`ackPending`). Sur un keypad physique cela se traduit par des appuis perdus.

### Design retenu : `{ cmd, count }` avec coalescing

```cpp
struct CmdEntry {
    String  cmd;
    uint8_t count = 1;  // nb de fois pressé pendant l'attente
};

static const int CMD_QUEUE_SIZE = 4;
static CmdEntry  s_queue[CMD_QUEUE_SIZE];
static int       s_qHead = 0;
static int       s_qLen  = 0;
static bool      s_ackPending = false;
```

**Enqueue** : si `cmd == queue[tail].cmd` → `tail.count++` (coalescing), sinon nouvelle entrée. Si queue pleine → drop (log warning).

**Dequeue + envoi** : appelé depuis `show_ok()` callback. Construit la commande finale avant d'envoyer :
- Commande `$J=` avec `count > 1` → parser et multiplier la distance axiale par `count`
  ```
  { "$J=G91G21X1F500", count=3 } → envoie "$J=G91G21X3F500"
  ```
- Commande standard (`$H`, `$X`…) → `count` ignoré, envoyé une seule fois

**`fncClientSend()` mis à jour** :
```cpp
void fncClientSend(const String& cmd) {
    if (!s_connected) { ESP_LOGW(...); return; }  // drop si déconnecté
    if (!s_ackPending) {
        sendNow(cmd);          // envoi immédiat
        s_ackPending = true;
    } else {
        enqueue(cmd);          // bufferiser avec coalescing
    }
}
```

**`show_ok()` callback** :
```cpp
extern "C" void show_ok() {
    s_ackPending = false;
    if (s_qLen > 0) {
        CmdEntry e = dequeue();
        String cmd = buildCmd(e);   // applique count pour les jogs
        sendNow(cmd);
        s_ackPending = true;
    }
}
```

### Limites

- `jog_cont` → ne passe **pas** par ce buffer (envoi brut, JogCancel sur KEY_UP)
- Buffer vidé sur déconnexion (pas de replay au reconnect)
- Taille 4 : suffisant avec le coalescing — on atteint rarement 2 commandes distinctes simultanées sur un keypad

---

## Plan d'implémentation

### Étape 1 — Intégrer GrblParserC

Copier `corpus/GrblParser/src/GrblParserC.h` et `GrblParserC.c` dans `src/`.

Câblages obligatoires (à implémenter dans `fnc_client.cpp`) :

```cpp
// Appelé par fnc_send_line() pour envoyer chaque octet
extern "C" void fnc_putchar(uint8_t c) {
    // Accumuler dans un buffer statique
    // Sur '\n' → s_ws.sendTXT(buffer) et vider le buffer
}

// Appelé par fnc_poll() — on ne tire pas, on pousse via collect()
extern "C" int fnc_getchar() { return -1; }

extern "C" int milliseconds() { return (int)millis(); }

// Real-time : 1 char, frame WS séparée, SANS \n
void fncClientRealtime(uint8_t byte) {
    s_ws.sendTXT(&byte, 1);
}
```

Flux de réception — dans le callback WS `WStype_TEXT` :
```cpp
// Au lieu de passer à s_textCb, pousser dans le parser :
for (size_t i = 0; i < length; i++) collect(payload[i]);
collect('\n');  // FluidNC envoie des lignes complètes par frame WS
```

### Étape 2 — Callbacks `show_*` (nouveau fichier `fnc_model.cpp`)

Implémenter les callbacks GrblParserC qui nous intéressent.
S'inspirer de `FluidDial-main/src/FluidNCModel.cpp`.

```cpp
// État interne
static state_t s_state = Disconnected;
state_t fncClientState() { return s_state; }

extern "C" void show_state(const char* state_string) {
    state_t prev = s_state;
    // decoder via state_map (cf FluidNCModel.cpp)
    if (prev == Disconnected && s_state != Disconnected) {
        // Reconnexion
        fnc_send_line("$G", 2000);       // modes GCode
        fnc_send_line("$RI=200", 2000);  // status reports auto toutes les 200ms
    }
    // Mettre à jour LED via ledSetState()
}

extern "C" void show_dro(const pos_t* axes, const pos_t* wcos,
                          bool isMpos, bool* limits, size_t n_axis) {
    // Stocker les positions pour le portail web
}

extern "C" void show_error(int error)  { ESP_LOGE("FNC", "error:%d", error); }
extern "C" void show_alarm(int alarm)  { ESP_LOGW("FNC", "ALARM:%d", alarm); }
extern "C" void show_ok()              { /* géré par _ackwait, rien à faire */ }
extern "C" void show_timeout()         { ESP_LOGW("FNC", "timeout"); }
```

**Watchdog déconnexion** (reprendre la logique de FluidNCModel.cpp) :
- `update_rx_time()` à chaque frame WS reçue
- Ping (`StatusReport`) après 4s de silence
- Déclarer `Disconnected` après 6s

**Ne pas implémenter `$RI=200`** si la version FluidNC ne le supporte pas — vérifier via `show_versions()`.

### Étape 3 — Mettre à jour l'API `fnc_client`

**`fnc_client.h`** :
```cpp
// Existant (signature inchangée) :
void fncClientSend(const String& cmd);   // → fnc_send_line(), bloque sur _ackwait

// Nouveaux :
void    fncClientRealtime(uint8_t byte);
void    fncClientJogContinuous(const String& cmd); // remplace distance par ±100000mm
state_t fncClientState();

// Supprimer :
// fncClientSetTextCallback() — remplacé par les callbacks GrblParserC
```

**`fncClientJogContinuous()`** : parser le `cmd` configuré pour extraire l'axe, le signe et le feedrate, puis reconstruire avec une distance ×100 000 :
```
"$J=G91G21X-1F500" → "$J=G91G21X-100000F500"
```

### Étape 4 — Mettre à jour `key_mapping`

Ajouter un champ `mode` dans la structure et le fichier JSON de config.

**`key_mapping.h`** :
```cpp
enum class KeyMode { ONCE, JOG_STEP, JOG_CONT };

struct KeyAction {
    String  cmd;
    KeyMode mode = KeyMode::ONCE;
};

KeyAction mappingResolve(uint8_t keycode);  // retourne {cmd, mode}
```

**JSON** (`config.json`) — exemple :
```json
"mappings": [
  { "key": 0x5C, "cmd": "$J=G91G21X-1F500", "mode": "jog_step" },
  { "key": 0x5E, "cmd": "$J=G91G21X1F500",  "mode": "jog_cont" },
  { "key": 0x5F, "cmd": "$J=G91G21Y-1F500", "mode": "jog_step" },
  { "key": 0x60, "cmd": "$J=G91G21Y1F500",  "mode": "jog_cont" },
  { "key": 0x58, "cmd": "$H",               "mode": "once"     }
]
```

Valeur par défaut si `mode` absent : `"once"`.

### Étape 5 — Nettoyer `main.cpp`

**Supprimer entièrement :**
```cpp
// Key repeat state
static uint8_t  s_heldKey  = 0;
static uint32_t s_heldAt   = 0;
static uint32_t s_repeatAt = 0;
// ... et tout le bloc "Key repeat" dans loop()
```

**Remplacer `executeCommand()` par une gestion KEY_DOWN / KEY_UP :**

```cpp
static uint8_t s_activeJogKey = 0;  // touche de jog continu en cours

// Dans le handler HID :
case HidEvent::Type::KEY_DOWN: {
    KeyAction action = mappingResolve(ev.keycode);
    if (action.cmd.length() == 0) break;
    switch (action.mode) {
        case KeyMode::ONCE:
        case KeyMode::JOG_STEP:
            fncClientSend(action.cmd);
            break;
        case KeyMode::JOG_CONT:
            fncClientJogContinuous(action.cmd);
            s_activeJogKey = ev.keycode;
            break;
    }
    break;
}
case HidEvent::Type::KEY_UP:
    if (ev.keycode == s_activeJogKey) {
        fncClientRealtime(0x85);  // JogCancel
        s_activeJogKey = 0;
    }
    break;
```

### Étape 6 — Portail web (mineur)

- Ajouter le champ `mode` dans l'UI de mapping des touches (dropdown : `once` / `jog_step` / `jog_cont`)
- Afficher l'état FluidNC courant dans le dashboard (Idle / Jog / Alarm / Disconnected...)

---

## Ordre d'exécution recommandé

```
1. GrblParserC + câblage WebSocket        → fnc_client.cpp
2. Callbacks show_*                        → fnc_model.cpp (nouveau)
3. API fncClientRealtime / JogContinuous   → fnc_client.h + fnc_client.cpp
4. key_mapping mode                        → key_mapping.h + key_mapping.cpp + JSON
5. main.cpp nettoyage + nouveau flux HID   → main.cpp
6. Portail web                             → src/data/app.js + index.html
```

---

## Invariants à respecter

- `GrblParserC.c` **ne pas modifier** — c'est une lib externe, l'adapter via les callbacks
- `fnc_send_line()` est bloquante par design (spin sur `_ackwait`) — c'est voulu pour les commandes standard et `jog_step`
- Les real-time commands (`fncClientRealtime`) ne passent **jamais** par `fnc_send_line()` ni par le buffer
- `fncClientJogContinuous()` ne doit envoyer qu'**un seul** `$J=` par appui — ne passe pas par le buffer
- `fncClientSend()` passe par le buffer circulaire — jamais de drop silencieux si connecté
- Le portail web reste accessible pendant le jog (WebSocket portal ≠ WebSocket FluidNC)
