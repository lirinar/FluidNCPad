"""
config_sync.py — Sauvegarde / restauration automatique de la config FluidNCPad

  pre:uploadfs  → GET  /api/config → config_backup.json
  post:uploadfs → POST /api/config ← config_backup.json  (avec retry après reboot)

Hosts tentés dans l'ordre : fluidncpad.local puis 192.168.4.1
"""

Import("env")  # noqa: F821  (variable PlatformIO injectée)

import json
import os
import time
import urllib.request
import urllib.error

# ── Paramètres ────────────────────────────────────────────────
BACKUP_FILE   = os.path.join(env.subst("$PROJECT_DIR"), "config_backup.json")  # noqa: F821
HOSTS         = ["192.168.10.230", "fluidncpad.local", "192.168.4.1"]
TIMEOUT_GET   = 3    # secondes
TIMEOUT_POST  = 5
RETRY_COUNT   = 12   # tentatives post-reboot
RETRY_DELAY   = 2    # secondes entre chaque tentative

# ── Helpers ───────────────────────────────────────────────────
def _get_config():
    for host in HOSTS:
        try:
            url = f"http://{host}/api/config"
            with urllib.request.urlopen(url, timeout=TIMEOUT_GET) as r:
                if r.status == 200:
                    return r.read().decode("utf-8"), host
        except Exception:
            pass
    return None, None


def _post_config(data: dict):
    payload = json.dumps(data).encode("utf-8")
    for host in HOSTS:
        try:
            req = urllib.request.Request(
                f"http://{host}/api/config",
                data=payload,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=TIMEOUT_POST) as r:
                if r.status == 200:
                    return host
        except Exception:
            pass
    return None


# ── Actions PlatformIO ────────────────────────────────────────
def backup_config(source, target, env):
    print("\n[FluidNCPad] Sauvegarde config avant upload FS…")
    raw, host = _get_config()
    if raw:
        with open(BACKUP_FILE, "w", encoding="utf-8") as f:
            f.write(raw)
        print(f"[FluidNCPad] ✓ Config sauvegardée depuis {host} → config_backup.json")
    else:
        print("[FluidNCPad] ⚠  Device non joignable — config non sauvegardée")


def restore_config(source, target, env):
    if not os.path.exists(BACKUP_FILE):
        print("[FluidNCPad] ⚠  Pas de config_backup.json — restauration ignorée")
        return

    print("[FluidNCPad] Attente reboot device…")
    for i in range(RETRY_COUNT):
        time.sleep(RETRY_DELAY)
        with open(BACKUP_FILE, encoding="utf-8") as f:
            try:
                data = json.load(f)
            except json.JSONDecodeError as e:
                print(f"[FluidNCPad] ✗ config_backup.json invalide : {e}")
                return
        host = _post_config(data)
        if host:
            print(f"[FluidNCPad] ✓ Config restaurée sur {host}")
            return
        print(f"[FluidNCPad]   … tentative {i+1}/{RETRY_COUNT}")

    print("[FluidNCPad] ✗ Config non restaurée — utilisez ⬆ Importer dans le portail")


env.AddPreAction("uploadfs", backup_config)   # noqa: F821
env.AddPostAction("uploadfs", restore_config)  # noqa: F821
