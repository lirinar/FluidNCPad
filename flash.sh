#!/usr/bin/env bash
# flash.sh — Build et flash firmware + LittleFS sur FluidNCPad
#
# Usage :
#   ./flash.sh          → build + upload firmware + upload FS
#   ./flash.sh --fs     → build + upload FS seulement
#   ./flash.sh --fw     → build + upload firmware seulement
#   ./flash.sh --port /dev/ttyUSB1   → forcer le port série

set -euo pipefail

PIO="$HOME/.platformio/penv/bin/pio"
ENV="yd-esp32-s3"

FS_ONLY=0
FW_ONLY=0
EXTRA_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --fs)   FS_ONLY=1 ;;
        --fw)   FW_ONLY=1 ;;
        --port) shift; EXTRA_ARGS+=(--upload-port "$1") ;;
        *)      echo "Option inconnue : $1"; exit 1 ;;
    esac
    shift
done

cd "$(dirname "$0")"

echo "═══════════════════════════════════════"
echo "  FluidNCPad — Flash script"
echo "═══════════════════════════════════════"

if [[ $FS_ONLY -eq 0 ]]; then
    echo ""
    echo "▶ Build firmware…"
    "$PIO" run -e "$ENV"

    echo ""
    echo "▶ Upload firmware…"
    "$PIO" run -e "$ENV" -t upload "${EXTRA_ARGS[@]}"
fi

if [[ $FW_ONLY -eq 0 ]]; then
    echo ""
    echo "▶ Build LittleFS image…"
    "$PIO" run -e "$ENV" -t buildfs

    echo ""
    echo "▶ Upload LittleFS…"
    "$PIO" run -e "$ENV" -t uploadfs "${EXTRA_ARGS[@]}"
fi

echo ""
echo "✓ Flash terminé."
